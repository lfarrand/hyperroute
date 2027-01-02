// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_enclosure_studio.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <numeric>
#include <sstream>

#ifdef KR_HAS_IMGUI
#include "imgui.h"
#endif

namespace kr {

GuiEnclosureStudio::GuiEnclosureStudio(EnclosureCodeOptions options) : options_(options) {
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
    dfm_report_ = {};
    step_drift_report_.reset();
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
        run_audits(board);
    } catch (const EnclosureCodeError& e) {
        diagnostic_ = e.what();
        error_line_ = e.line;
    } catch (const std::invalid_argument& e) {
        diagnostic_ = e.what();
        error_line_ = 1;
    }
}

void GuiEnclosureStudio::run_audits(const KiCadPcb& board) {
    if (solid_) {
        const auto spec = extract_enclosure_dfm_spec(*solid_, board, options_, cnc_cutter_radius_mm_, draft_deg_,
                                                     bend_radius_mm_, bend_relief_mm_);
        dfm_report_ = audit_enclosure_dfm(process_, spec);
    } else {
        dfm_report_ = {};
    }
    if (reference_housing_) {
        const double z_bottom =
            reference_pcb_bottom_z_mm_ >= 0.0 ? reference_pcb_bottom_z_mm_ : (options_.wall_mm + options_.standoff_mm);
        step_drift_report_ = audit_step_pcb_drift(*reference_housing_, board, z_bottom, drift_options_);
    } else {
        step_drift_report_.reset();
    }
}

void GuiEnclosureStudio::set_process(EnclosureProcess process, const KiCadPcb& board) {
    enclosure_process_rule(process);
    process_ = process;
    run_audits(board);
}

void GuiEnclosureStudio::set_process(EnclosureProcess process) {
    enclosure_process_rule(process);
    process_ = process;
}

void GuiEnclosureStudio::set_cnc_cutter_radius_mm(double radius_mm, const KiCadPcb& board) {
    if (!std::isfinite(radius_mm) || radius_mm < 0.0) {
        throw std::invalid_argument("CNC cutter radius must be finite and non-negative");
    }
    cnc_cutter_radius_mm_ = radius_mm;
    run_audits(board);
}

void GuiEnclosureStudio::set_cnc_cutter_radius_mm(double radius_mm) {
    if (!std::isfinite(radius_mm) || radius_mm < 0.0) {
        throw std::invalid_argument("CNC cutter radius must be finite and non-negative");
    }
    cnc_cutter_radius_mm_ = radius_mm;
}

void GuiEnclosureStudio::set_process_params(double draft_deg, double bend_radius_mm, double bend_relief_mm,
                                            const KiCadPcb& board) {
    if (!std::isfinite(draft_deg) || draft_deg < 0.0 || !std::isfinite(bend_radius_mm) || bend_radius_mm < 0.0 ||
        !std::isfinite(bend_relief_mm) || bend_relief_mm < 0.0) {
        throw std::invalid_argument("Process DFM parameters must be finite and non-negative");
    }
    draft_deg_ = draft_deg;
    bend_radius_mm_ = bend_radius_mm;
    bend_relief_mm_ = bend_relief_mm;
    run_audits(board);
}

void GuiEnclosureStudio::load_reference_step(std::string_view step_ascii,
                                             const KiCadPcb& board,
                                             const std::map<std::string, std::string>& role_map,
                                             double pcb_bottom_z_mm,
                                             const StepDriftOptions& drift_options) {
    reference_housing_ = parse_step_housing(step_ascii, role_map);
    reference_pcb_bottom_z_mm_ = pcb_bottom_z_mm;
    drift_options_ = drift_options;
    run_audits(board);
}

void GuiEnclosureStudio::clear_reference_step() {
    reference_housing_.reset();
    step_drift_report_.reset();
    reference_pcb_bottom_z_mm_ = -1.0;
}

std::string GuiEnclosureStudio::dfm_report_json() const {
    if (!step_drift_report_.has_value()) return dfm_report_.to_json();
    return "{\"process_dfm\":" + dfm_report_.to_json() + ",\"step_drift\":" + step_drift_report_->to_json() + "}";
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
    s << "  |  " << enclosure_process_name(process_) << " DFM ";
    if (dfm_report_.ok())
        s << "OK";
    else
        s << dfm_report_.error_count() << " errors";
    if (step_drift_report_.has_value()) {
        s << "  |  STEP drift ";
        if (step_drift_report_->ok())
            s << "OK";
        else
            s << step_drift_report_->error_count() << " issues";
    }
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

#ifdef KR_HAS_IMGUI
void GuiEnclosureStudio::draw(const KiCadPcb& board, const GuiThemeTokens& theme, const ExportHook& hook,
                              size_t revision) {
    if (!revision_ && script().empty())
        select(EnclosurePreset::BossesVents, board);
    else if (revision_ != revision)
        rebuild(board);
    revision_ = revision;
    ImGui::PushID(this);
    const auto available = ImGui::GetContentRegionAvail();
    const bool wide = available.x >= 48 * ImGui::GetFontSize();
    // Keep a usable viewport even for boards with a long list of clashes.
    ImGui::BeginChild("##EnclosureControls", wide ? ImVec2(available.x * .46f, 0) : ImVec2(0, available.y * .52f));
    int choice = int(preset_);
    if (ImGui::Combo("Preset", &choice, "Snap-fit Case\0Bosses + Vents\0DIN Rail\0Custom Script\0"))
        select(EnclosurePreset(choice), board);
    int proc_choice = int(process_);
    if (ImGui::Combo("Process", &proc_choice,
                     "FDM\0SLA\0SLS\0CNC\0SheetMetal\0Silicone\0InjectionMolding\0")) {
        set_process(EnclosureProcess(proc_choice), board);
    }
    if (process_ == EnclosureProcess::CNC) {
        float cutter = float(cnc_cutter_radius_mm_);
        if (ImGui::SliderFloat("CNC Cutter R", &cutter, 0.25f, 8.0f, "%.2f mm")) {
            set_cnc_cutter_radius_mm(double(cutter), board);
        }
    }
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
    if (!dfm_report_.findings.empty()) {
        for (const auto& finding : dfm_report_.findings) {
            ImGui::TextWrapped("[%s] %s (%s): %.3f / %.3f %s",
                               finding.severity == EnclosureDfmSeverity::Error ? "ERR" : "WARN",
                               finding.check_id.c_str(), finding.feature.c_str(), finding.actual, finding.required,
                               finding.unit.c_str());
        }
    }
    if (step_drift_report_.has_value() && !step_drift_report_->findings.empty()) {
        for (const auto& finding : step_drift_report_->findings) {
            ImGui::TextWrapped("[STEP] %s (%s): %.3f %s", finding.check_id.c_str(), finding.feature.c_str(),
                               finding.actual, finding.unit.c_str());
        }
    }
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
