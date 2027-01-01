// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_enclosure_studio.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <numeric>
#include <numbers>
#include <sstream>

#ifdef KR_HAS_IMGUI
#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include <filesystem>
#include <fstream>
#endif

namespace kr {

GuiEnclosureStudio::GuiEnclosureStudio(EnclosureCodeOptions options) : options_(options) {
}

GuiEnclosureStudio::GuiEnclosureStudio(const GuiEnclosureStudio& other)
    : wireframe(other.wireframe),
      options_(other.options_),
      buffer_(other.buffer_),
      solid_(other.solid_),
      edges_(other.edges_),
      diagnostic_(other.diagnostic_),
      export_error_(other.export_error_),
      error_line_(other.error_line_),
      revision_(other.revision_),
      preset_(other.preset_),
      yaw_(other.yaw_),
      pitch_(other.pitch_),
      zoom_(other.zoom_) {
}

void GuiEnclosureStudio::swap_code_mode(GuiEnclosureStudio& other) noexcept {
    std::swap(wireframe, other.wireframe);
    std::swap(options_, other.options_);
    std::swap(buffer_, other.buffer_);
    std::swap(solid_, other.solid_);
    std::swap(edges_, other.edges_);
    std::swap(diagnostic_, other.diagnostic_);
    std::swap(export_error_, other.export_error_);
    std::swap(error_line_, other.error_line_);
    std::swap(revision_, other.revision_);
    std::swap(preset_, other.preset_);
    std::swap(yaw_, other.yaw_);
    std::swap(pitch_, other.pitch_);
    std::swap(zoom_, other.zoom_);
}

void GuiEnclosureStudio::select(EnclosurePreset preset, const KiCadPcb& board) {
    if (preset == EnclosurePreset::Custom) {
        preset_ = preset;
        return;
    }
    try {
        auto source = generate_starter_enclosure_script(board, options_);
        if (preset == EnclosurePreset::SnapFit) {
            constexpr std::string_view closed = "shell(wall,wall)";
            source.replace(source.find(closed), closed.size(), "shell(wall)");
            source += "# Opposed snap ledges below the rim\n"
                      "join box(x+wall,y+d*.35,roof-wall,wall,d*.3,wall)\n"
                      "join box(x+w-2*wall,y+d*.35,roof-wall,wall,d*.3,wall)\n";
        } else if (preset == EnclosurePreset::DinRail) {
            source += "# 35 mm rail seat and retaining lips\n"
                      "let mid = y+d/2\n"
                      "join box(x,mid-20,-wall,w,40,wall)\n"
                      "join box(x,mid-20,-wall-6,w,2,6)\n"
                      "join box(x,mid+18,-wall-6,w,2,6)\n"
                      "join box(x,mid-18,-wall-6,w,2,2)\n"
                      "join box(x,mid+16,-wall-6,w,2,2)\n";
        }
        edit(source, board);
        preset_ = preset;
    } catch (const EnclosureCodeError& e) {
        solid_.reset();
        diagnostic_ = e.what();
        error_line_ = e.line;
    }
}

void GuiEnclosureStudio::edit(std::string_view text, const KiCadPcb& board) {
    if (text.size() >= buffer_.size() || text.find('\0') != std::string_view::npos)
        throw EnclosureCodeError(1, "Invalid editor input");
    std::copy(text.begin(), text.end(), buffer_.begin());
    buffer_[text.size()] = 0;
    preset_ = EnclosurePreset::Custom;
    rebuild(board);
}

void GuiEnclosureStudio::rebuild(const KiCadPcb& board) {
    solid_.reset();
    diagnostic_.clear();
    export_error_.clear();
    error_line_ = 0;
    try {
        solid_ = compile_enclosure_script(board, script(), options_);
        // Draw each crease once. Suppress coplanar triangulation diagonals and
        // the internal subdivisions introduced by boolean intersections.
        auto& mesh = solid_->body().mesh;
        edges_.assign(mesh.size(), 0);
        std::map<std::pair<EnclosurePoint, EnclosurePoint>, EnclosurePoint> adjacent;
        for (auto& face : solid_->faces()) {
            for (size_t i = face.first; i < face.first + face.count; ++i) {
                for (int k = 0; k < 3; ++k) {
                    auto key = std::minmax(mesh[i][k], mesh[i][(k + 1) % 3]);
                    auto [it, added] = adjacent.emplace(key, face.normal);
                    if (added) continue;
                    if (std::inner_product(face.normal.begin(), face.normal.end(), it->second.begin(), 0.) <
                        .99999)
                        edges_[i] |= 1u << k;
                    adjacent.erase(it);
                }
            }
        }
    } catch (const EnclosureCodeError& e) {
        diagnostic_ = e.what();
        error_line_ = e.line;
    } catch (const std::invalid_argument& e) {
        diagnostic_ = e.what();
        error_line_ = 1;
    }
}

std::string GuiEnclosureStudio::badge() const {
    if (!solid_) return diagnostic_;
    auto& body = solid_->body();
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::fixed << std::setprecision(2) << "1 solid body, manifold verified  |  "
      << body.verification.volume_mm3 << " mm^3  |  " << body.mass_g << " g  |  min wall " << solid_->min_wall_mm()
      << " mm  |  " << solid_->collisions().size() << " collisions";
    if (!solid_->exportable()) s << "  |  wall below limit";
    return s.str();
}

void GuiEnclosureStudio::export_to(EnclosureFormat format, const ExportHook& hook) const {
    if (!solid_ || !hook) throw std::invalid_argument("No solid or export destination");
    hook(format, solid_->export_bytes(format));
}

void GuiEnclosureStudio::orbit(double dx, double dy, double wheel) {
    yaw_ += dx * .01;
    pitch_ = std::clamp(pitch_ + dy * .01, -1.55, 1.55);
    zoom_ = std::clamp(zoom_ * std::exp(wheel * .12), .15, 8.);
}

double detail::enclosure_preview_scale(double width, double height, double projected_w, double projected_h) {
    return .92 * std::min(width / std::max(projected_w, 1e-6), height / std::max(projected_h, 1e-6));
}

std::vector<EnclosurePreviewTriangle> GuiEnclosureStudio::preview(double w, double h) const {
    std::vector<EnclosurePreviewTriangle> frame;
    if (!solid_ || w <= 0 || h <= 0) return frame;
    auto& body = solid_->body();
    auto [lo, hi] = body.verification.bounds;
    const double c = std::cos(yaw_), s = std::sin(yaw_), ct = std::cos(pitch_), st = std::sin(pitch_);
    const double dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    const double projected_w = dx * std::abs(c) + dy * std::abs(s);
    const double projected_h = (dx * std::abs(s) + dy * std::abs(c)) * std::abs(st) + dz * std::abs(ct);
    const double scale = zoom_ * detail::enclosure_preview_scale(w, h, projected_w, projected_h);
    for (auto& face : solid_->faces()) {
        auto [nx, ny, nz] = face.normal;
        double facing = (nx * s + ny * c) * ct + nz * st;
        if (!wireframe && facing <= 0) continue;
        for (size_t j = 0; j < face.count; ++j) {
            auto& f = body.mesh[face.first + j];
            EnclosurePreviewTriangle t{};
            t.edges = edges_[face.first + j];
            t.light = std::clamp(.52 + .22 * facing + .24 * nz - .14 * nx, .22, 1.);
            for (int i = 0; i < 3; ++i) {
                auto v = f[i];
                for (int k = 0; k < 3; ++k) v[k] -= (lo[k] + hi[k]) * .5;
                auto [x, y, z] = v;
                double d = x * s + y * c;
                t.points[i] = {w * .5 + scale * (x * c - y * s), h * .5 + scale * (d * st - z * ct)};
                t.depth += (d * ct + z * st) / 3;
            }
            frame.push_back(t);
        }
    }
    std::stable_sort(frame.begin(), frame.end(), [](auto& a, auto& b) { return a.depth < b.depth; });
    return frame;
}

LiveCanvasDock::LiveCanvasDock(const KiCadPcb& pcb) : board(pcb) {
    if (board.idx_error.empty()) {
        panel = std::make_unique<McadReviewPanel>(board.host);
        target = board.host.board.items.begin()->first;
    }
}

// Publish only the poses that the bridge changed. Keep unrelated drag previews.
void LiveCanvasDock::publish(bool rollback) {
    auto& c = board.canvas;
    if (!panel || c.fold_report()) throw std::invalid_argument("Open a flat assembly for IDX changes");
    const auto before = board.host.board.items;
    if (rollback)
        panel->rollback();
    else
        panel->commit();
    for (const auto& [id, item] : board.host.board.items) {
        if (before.at(id) == item) continue;
        const auto p = item.points.front();
        if (item.kind == IdxKind::Outline) {
            const auto q = item.points.at(1);
            board.outlines_mm = {{{p.x / 1e6, p.y / 1e6},
                                  {q.x / 1e6, p.y / 1e6},
                                  {q.x / 1e6, q.y / 1e6},
                                  {p.x / 1e6, q.y / 1e6}}};
        }
        if (item.kind != IdxKind::Component) continue;
        const auto& path = board.host.parts.at(id).refdes;
        c.select(path);
        const auto t = c.pose(path);
        const double angle = std::atan2(t.x.y, t.x.x) * 180 / std::numbers::pi;
        c.drag({p.x / 1e6 - t.origin.x, p.y / 1e6 - t.origin.y, 0}, -item.angle / 1000. - angle);
    }
}

#ifdef KR_HAS_IMGUI
namespace {
std::string local_bytes(const std::string& path) {
    if (path.find("://") != path.npos || path.starts_with("//") || path.starts_with("\\\\"))
        throw std::invalid_argument("Select a local file");
    std::ifstream input(std::filesystem::path(std::u8string(path.begin(), path.end())),
                        std::ios::binary | std::ios::ate);
    const auto size = input.tellg();
    if (size <= 0 || size > 64 * 1024 * 1024)
        throw std::invalid_argument("Check the local file and the 64 MiB limit");
    std::string bytes(size_t(size), '\0');
    input.seekg(0);
    if (!input.read(bytes.data(), size)) throw std::invalid_argument("Cannot read the file");
    return bytes;
}

template <class Action> void attempt(std::string& error, Action action) {
    try {
        error.clear();
        action();
    } catch (const std::exception& e) {
        error = e.what();
    }
}
} // namespace

void LiveCanvasDock::draw_review() {
    ImGui::SeparatorText("MCAD CoDesigner / IDX");
    if (!panel) {
        ImGui::TextWrapped("%s", board.idx_error.c_str());
        return;
    }
    const auto& base = board.host.board;
    ImGui::TextWrapped("Commit changes to this local assembly only.");
    if (ImGui::BeginCombo("Target", target.c_str())) {
        for (const auto& [key, item] : base.items)
            if (ImGui::Selectable(key.c_str(), target == key)) {
                target = key;
                counter.clear();
            }
        ImGui::EndCombo();
    }
    const auto& item = base.items.at(target);
    const bool move = item.shape == IdxShape::Pose;
    if (move)
        ImGui::InputInt2("Offset (nm)", edit.data());
    else
        ImGui::InputInt4("Bounds (nm)", edit.data());
    if (ImGui::Button(counter.empty() ? "Propose" : "Send counter"))
        attempt(error, [&] {
            McadDelta delta;
            IdxPoint p{edit[0], edit[1]};
            const McadRect rect{p, {edit[2], edit[3]}};
            switch (item.kind) {
            case IdxKind::Component:
                delta = MoveComponent{p};
                break;
            case IdxKind::MountingHole:
                delta = EditMountingHole{p};
                break;
            case IdxKind::Outline:
                delta = EditBoardOutline{rect};
                break;
            case IdxKind::Keepout:
                delta = EditKeepoutRegion{rect};
                break;
            default:
                throw std::invalid_argument("Unsupported edit");
            }
            auto side = !counter.empty() && panel->diff(counter).request.author_side == McadSide::ECAD
                            ? McadSide::MCAD
                            : McadSide::ECAD;
            panel->propose({"local-" + std::to_string(panel->rows().size()),
                            side,
                            base.board_sha256,
                            "Local review",
                            target,
                            delta,
                            {},
                            counter});
            counter.clear();
        });
    ImGui::InputTextMultiline("##IDX", &document, {-1, ImGui::GetTextLineHeight() * 4});
    if (ImGui::Button("Copy baseline to editor")) document = idx_xml(base);
    const auto digest = input_sha256(document);
    ImGui::TextWrapped("Document SHA-256 %s", digest.c_str());
    if (ImGui::Button("Trust and preview IDX"))
        attempt(error, [&] {
            panel->import_idx(document, [&](std::string_view data) { return input_sha256(data) == digest; });
        });
    constexpr std::array states{"Proposed",  "Accepted",    "Rejected", "Counter",
                                "Committed", "Rolled back", "Stale"};
    for (const auto& id : panel->rows()) {
        const auto& row = panel->diff(id);
        ImGui::PushID(id.c_str());
        ImGui::TextWrapped("%s  %s  %s", row.request.target.c_str(), states.at(size_t(row.state)),
                           row.reason.c_str());
        for (size_t i = 0; i < row.before.points.size(); ++i) {
            auto a = row.before.points[i], b = row.proposed.points[i];
            ImGui::Text("%.4f, %.4f -> %.4f, %.4f mm", a.x / 1e6, a.y / 1e6, b.x / 1e6, b.y / 1e6);
        }
        ImGui::Text("Angle %.3f -> %.3f deg", row.before.angle / 1e3, row.proposed.angle / 1e3);
        if (row.counter_offset_nm)
            ImGui::Text("Add %.4f, %.4f mm", row.counter_offset_nm->x / 1e6, row.counter_offset_nm->y / 1e6);
        if (row.state == McadState::PROPOSED || row.state == McadState::COUNTER_PROPOSED) {
            auto reviewer = row.request.author_side == McadSide::MCAD ? McadSide::ECAD : McadSide::MCAD;
            ImGui::Text("Review as %s", reviewer == McadSide::ECAD ? "ECAD" : "MCAD");
            if (ImGui::Button("Accept"))
                attempt(error, [&] { panel->decide(id, reviewer, IdxDecision::Accept); });
            ImGui::SameLine();
            if (ImGui::Button("Reject"))
                attempt(error, [&] { panel->decide(id, reviewer, IdxDecision::Reject); });
            ImGui::SameLine();
            if (ImGui::Button("Counter")) {
                target = row.request.target;
                counter = id;
            }
            if (ImGui::Button("Export IDX to editor"))
                attempt(error, [&] { document = panel->export_idx(id); });
        }
        ImGui::PopID();
    }
    if (ImGui::Button("Commit")) attempt(error, [&] { publish(false); });
    ImGui::SameLine();
    if (ImGui::Button("Roll back")) attempt(error, [&] { publish(true); });
}

void LiveCanvasDock::draw() {
    auto& c = board.canvas;
    auto& io = ImGui::GetIO();
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows) && !io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_2, false)) c.view.hotkey('2');
        if (ImGui::IsKeyPressed(ImGuiKey_3, false)) c.view.hotkey('3');
    }
    ImGui::BeginChild("##LiveControls", {std::min(365.f, ImGui::GetContentRegionAvail().x * .46f), 0});
    if (ImGui::Button("2  Plan")) c.view.hotkey('2');
    ImGui::SameLine();
    if (ImGui::Button("3  Assembly")) c.view.hotkey('3');
    ImGui::TextWrapped("Drag a part to move it. Use the wheel to zoom. Drag with the right button to orbit.");
    ImGui::TextWrapped("Footprints use envelopes. Default height is 1 mm. Enter a reference to fit a model.");
    if (!c.fold_report()) {
        ImGui::InputText("Local path", &file);
        ImGui::InputText("Instance", &instance);
        ImGui::Combo("Model", &kind, "Heatsink\0Busbar\0Connector\0Enclosure\0");
        if (ImGui::Button("Import STEP / GLB"))
            attempt(error, [&] {
                AssemblyTransform at;
                at.origin = {c.view.focus_x_nm / 1e6, c.view.focus_y_nm / 1e6, 0};
                c.import(local_bytes(file), instance,
                         kind == 3   ? AssemblyGroup::Enclosure
                         : kind == 2 ? AssemblyGroup::Connector
                                     : AssemblyGroup::Fixture,
                         at);
            });
        if (ImGui::Button("Load fold sidecar"))
            attempt(error, [&] { c.folds(local_bytes(file), board.thickness_mm); });
    }
    if (c.fold_report()) {
        float pct = float(c.fraction() * 100);
        if (ImGui::SliderFloat("Fold", &pct, 0, 100, "%.1f%%", ImGuiSliderFlags_AlwaysClamp))
            c.scrub(pct / 100.);
        const auto& report = *c.fold_report();
        ImGui::Text("Full sweep: %s", report.status == FoldStatus::Pass   ? "Clear"
                                      : report.status == FoldStatus::Fail ? "Contact"
                                                                          : "Unresolved");
    }
    if (ImGui::BeginCombo("Select", c.view.selection.empty() ? "" : c.view.selection.begin()->c_str())) {
        for (const auto& part : c.instances())
            if (ImGui::Selectable(part.instance_path.c_str())) c.select(part.instance_path);
        ImGui::EndCombo();
    }
    if (!c.view.selection.empty() && !c.fold_report()) {
        auto p = c.pose(*c.view.selection.begin()).origin;
        float xyz[]{float(p.x), float(p.y), float(p.z)};
        if (ImGui::DragFloat3("XYZ (mm)", xyz, .01f))
            attempt(error, [&] { c.drag({xyz[0] - p.x, xyz[1] - p.y, xyz[2] - p.z}, 0); });
        if (ImGui::Button("Rotate 15 deg")) c.drag({}, 15);
    }
    if (const auto& hit = c.query().closest)
        ImGui::TextWrapped("%s / %s  %.5f mm", hit->first.c_str(), hit->second.c_str(), hit->gap_mm);
    for (const auto& hit : c.query().contacts)
        ImGui::TextWrapped("%s [%zu:%zu] / %s [%zu:%zu]  %.5f mm  %.5f mm^3", hit.first.c_str(),
                           hit.first_piece, hit.first_face, hit.second.c_str(), hit.second_piece,
                           hit.second_face, hit.gap_mm, hit.volume_mm3);
    if (!error.empty()) ImGui::TextWrapped("%s", error.c_str());
    draw_review();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("##LiveCanvas");
    const auto start = ImGui::GetCursorScreenPos();
    auto size = ImGui::GetContentRegionAvail();
    ImGui::InvisibleButton("##Board", {std::max(size.x, 1.f), std::max(size.y, 1.f)},
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const ImVec2 centre{start.x + size.x * .5f, start.y + size.y * .5f};
    if (ImGui::IsItemHovered())
        c.view.pixels_per_mm = std::clamp(c.view.pixels_per_mm * std::exp(io.MouseWheel * .12), .01, 10000.);
    if (ImGui::IsItemActive() && ImGui::IsMouseDragging(1)) {
        c.yaw_deg += io.MouseDelta.x;
        c.elevation_deg = std::clamp(c.elevation_deg + io.MouseDelta.y, 5., 90.);
    }
    if (!c.fold_report() && dragging && ImGui::IsItemActive() && ImGui::IsMouseDragging(0)) {
        auto d = c.board_delta({io.MouseDelta.x, io.MouseDelta.y});
        attempt(error, [&] { c.drag({d.x, d.y, 0}, 0); });
    }
    auto* draw = ImGui::GetWindowDrawList();
    auto screen = [&](Vec2 p) { return ImVec2{centre.x + float(p.x), centre.y + float(p.y)}; };
    if (!c.fold_report())
        for (const auto& ring : board.outlines_mm) {
            for (auto p : ring)
                draw->PathLineTo(screen(c.project({p.x, p.y, 0})));
            draw->PathStroke(IM_COL32(90, 200, 170, 255), ImDrawFlags_Closed, 2);
        }
    if (panel && !c.fold_report()) {
        for (const auto& [id, item] : board.host.board.items) {
            const auto p = item.points.front();
            auto at = [&](IdxPoint point) { return screen(c.project({point.x / 1e6, point.y / 1e6, 0})); };
            if (item.kind == IdxKind::MountingHole)
                draw->AddCircle(at(p), float(item.drill / 2e6 * c.view.pixels_per_mm),
                                IM_COL32(215, 220, 230, 255));
            if (item.kind == IdxKind::Keepout) {
                for (auto pt : item.points)
                    draw->PathLineTo(at(pt));
                draw->PathStroke(IM_COL32(245, 173, 67, 255), ImDrawFlags_Closed, 2);
            }
        }
    }
    std::string picked;
    for (const auto& f : c.faces()) {
        std::vector<ImVec2> poly;
        for (auto p : f.pixels)
            poly.push_back(screen(p));
        if (ImGui::IsItemClicked() &&
            point_in_polygon({io.MousePos.x - centre.x, io.MousePos.y - centre.y}, f.pixels))
            picked = f.path;
        if (sizeof(ImDrawIdx) == 2 && !(draw->Flags & ImDrawListFlags_AllowVtxOffset) &&
            size_t(draw->VtxBuffer.Size) + poly.size() * 8 > 64000)
            break;
        const auto color = f.warning                           ? IM_COL32(255, 68, 48, 240)
                           : c.view.selection.contains(f.path) ? IM_COL32(255, 185, 65, 200)
                                                               : IM_COL32(67, 143, 196, 155);
        draw->AddConvexPolyFilled(poly.data(), int(poly.size()), color);
        draw->AddPolyline(poly.data(), int(poly.size()), IM_COL32(27, 52, 70, 255), ImDrawFlags_Closed, 1);
    }
    if (ImGui::IsItemClicked()) dragging = !picked.empty();
    if (!picked.empty()) c.select(picked);
    if (const auto& hit = c.query().closest) {
        const auto a = screen(c.project(hit->p_a)), b = screen(c.project(hit->p_b));
        draw->AddLine(a, b, IM_COL32(255, 100, 80, 255), 3);
        draw->AddText(a, IM_COL32_WHITE, (std::to_string(hit->gap_mm) + " mm").c_str());
    }
    ImGui::EndChild();
}

void GuiEnclosureStudio::draw(const KiCadPcb& board, const GuiThemeTokens& theme, const ExportHook& hook,
                              size_t revision) {
    if (!revision_ && script().empty())
        select(EnclosurePreset::BossesVents, board);
    else if (revision_ != revision)
        rebuild(board);
    if (revision_ != revision) live_.reset();
    revision_ = revision;
    ImGui::PushID(this);
    if (ImGui::Button(live_ ? "Close live assembly" : "Live PCB and MCAD")) {
        if (live_)
            live_.reset();
        else
            attempt(export_error_, [&] { live_ = std::make_unique<LiveCanvasDock>(board); });
    }
    if (live_) {
        live_->draw();
        ImGui::PopID();
        return;
    }
    const auto available = ImGui::GetContentRegionAvail();
    const bool wide = available.x >= 48 * ImGui::GetFontSize();
    // Keep a usable viewport even for boards with a long list of clashes.
    ImGui::BeginChild("##EnclosureControls", wide ? ImVec2(available.x * .46f, 0) : ImVec2(0, available.y * .52f));
    int choice = int(preset_);
    if (ImGui::Combo("Preset", &choice, "Snap-fit Case\0Bosses + Vents\0DIN Rail\0Custom Script\0"))
        select(EnclosurePreset(choice), board);
    ImGui::BeginDisabled(preset_ == EnclosurePreset::Custom);
    float wall = float(options_.wall_mm), height = float(options_.headroom_mm);
    bool change = ImGui::SliderFloat("Wall", &wall, .8f, 5, "%.2f mm");
    change |= ImGui::SliderFloat("Headroom", &height, 4, 60, "%.1f mm");
    if (change) {
        options_.wall_mm = wall;
        options_.headroom_mm = height;
        select(preset_, board);
    }
    ImGui::EndDisabled();
    if (ImGui::InputTextMultiline("##script", buffer_.data(), buffer_.size(),
                                  {-1, ImGui::GetTextLineHeight() * 11}, ImGuiInputTextFlags_AllowTabInput)) {
        preset_ = EnclosurePreset::Custom;
        rebuild(board);
    }
    if (ImGui::Button("Rebuild")) rebuild(board);
    ImGui::SameLine();
    ImGui::Checkbox("Wireframe", &wireframe);
    auto color = [](GuiColor c, double k = 1.) {
        return ImVec4(float(c.r * k), float(c.g * k), float(c.b * k), c.a);
    };
    bool ready = solid_ && solid_->exportable();
    auto fg = !solid_                                   ? theme.status_error_fg
              : !ready || !solid_->collisions().empty() ? theme.status_warn_fg
                                                        : theme.status_ok_fg;
    ImGui::PushStyleColor(ImGuiCol_Text, color(fg));
    ImGui::TextWrapped("%s", badge().c_str());
    ImGui::PopStyleColor();
    if (solid_ && !solid_->collisions().empty())
        ImGui::TextWrapped("Parts overlap the enclosure. Check interference depths before exporting.");
    if (solid_)
        for (const auto& clash : solid_->collisions())
            ImGui::Text("%s  %.3f mm", clash.reference.c_str(), clash.interference_mm);
    ImGui::BeginDisabled(!ready || !hook);
    constexpr std::array names{"STEP", "3MF", "STL", "OBJ"};
    for (size_t i = 0; i < names.size(); ++i) {
        if (i) ImGui::SameLine();
        if (ImGui::Button(names[i])) {
            export_error_.clear();
            try {
                export_to(EnclosureFormat(i), hook);
            } catch (const std::exception& e) {
                export_error_ = e.what();
            }
        }
    }
    ImGui::EndDisabled();
    if (!export_error_.empty()) ImGui::TextWrapped("%s", export_error_.c_str());
    ImGui::EndChild();
    if (wide) ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::TextDisabled("Drag to orbit  /  Scroll to zoom");
    auto p = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
    size.x = std::max(size.x, 1.f);
    size.y = std::max(size.y, 160.f);
    ImVec2 end{p.x + size.x, p.y + size.y};
    ImGui::InvisibleButton("##orbit", size);
    auto& io = ImGui::GetIO();
    if (ImGui::IsItemActive()) orbit(io.MouseDelta.x, io.MouseDelta.y, 0);
    if (ImGui::IsItemHovered()) orbit(0, 0, io.MouseWheel);
    auto* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(p, end, true);
    draw->AddRectFilled(p, end, ImGui::GetColorU32(color(theme.canvas_bg)));
    auto frame = preview(size.x, size.y);
    if (wireframe) std::erase_if(frame, [](auto& t) { return t.edges == 0; });
    // A backend without vertex offsets must stay within a single index page.
    // Only the preview is decimated. The verified export retains every face.
    auto flags = draw->Flags;
    draw->Flags &= ~(ImDrawListFlags_AntiAliasedFill | ImDrawListFlags_AntiAliasedLines);
    size_t stride = 1;
    if (sizeof(ImDrawIdx) == 2 && !(flags & ImDrawListFlags_AllowVtxOffset)) {
        auto room = size_t(std::max(0, 64000 - draw->VtxBuffer.Size)) / (wireframe ? 12 : 3);
        if (!room)
            frame.clear();
        else
            stride = std::max(size_t(1), (frame.size() + room - 1) / room);
    }
    for (size_t i = 0; i < frame.size(); i += stride) {
        auto& t = frame[i];
        ImVec2 a[3];
        for (int j = 0; j < 3; ++j) a[j] = {p.x + float(t.points[j].x), p.y + float(t.points[j].y)};
        if (wireframe) {
            auto stroke = ImGui::GetColorU32(color(theme.accent_secondary));
            for (int k = 0; k < 3; ++k)
                if (t.edges & (1u << k)) draw->AddLine(a[k], a[(k + 1) % 3], stroke);
        } else
            draw->AddTriangleFilled(a[0], a[1], a[2], ImGui::GetColorU32(color(theme.accent_primary, t.light)));
    }
    draw->Flags = flags;
    draw->PopClipRect();
    ImGui::EndGroup();
    ImGui::PopID();
}
#endif
} // namespace kr
