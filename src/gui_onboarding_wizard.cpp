// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_onboarding_wizard.hpp"

#include "strict_json.hpp"
#include "gui_runner.hpp"

#include <algorithm>
#include <exception>
#include <utility>

#ifdef KR_HAS_IMGUI
#include "imgui.h"
#endif

namespace kr {
namespace {

using Wizard = GuiOnboardingWizard;
using Check = Wizard::Check;
using Status = Wizard::Status;
namespace ai = local_ai_manager;

// The strict parser validates escaped code points. Validate raw UTF-8 too,
// including values supplied by the file picker before they reach the writer.
bool valid_text(std::string_view text) {
    if (text.empty() || text.size() > 32768) return false;
    for (std::size_t i = 0; i < text.size();) {
        const auto c = static_cast<unsigned char>(text[i++]);
        if (c < 32 || c == 127) return false;
        if (c < 128) continue;
        if (c < 0xc2 || c > 0xf4) return false;
        const std::size_t count = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        if (text.size() - i < count) return false;
        const auto second = static_cast<unsigned char>(text[i]);
        if ((c == 0xe0 && second < 0xa0) || (c == 0xed && second >= 0xa0) ||
            (c == 0xf0 && second < 0x90) || (c == 0xf4 && second >= 0x90)) return false;
        for (std::size_t j = 0; j < count; ++j)
            if ((text[i++] & 0xc0) != 0x80) return false;
    }
    return true;
}

bool local_path(std::string_view path) {
    if (!valid_text(path)) return false;
    if (path[0] == '/') return !path.starts_with("//") && !path.starts_with("/\\");
    return path.size() > 3 && ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
           path[1] == ':' && (path[2] == '/' || path[2] == '\\');
}

std::size_t separator(std::string_view path) {
    return path.find_last_of(path.starts_with('/') ? "/" : "/\\");
}

bool project_path(std::string_view path) {
    if (!local_path(path)) return false;
    const auto name = path.substr(separator(path) + 1);
    const auto dot = name.rfind('.');
    if (!dot || dot == name.npos) return false;
    std::string ext(name.substr(dot));
    for (char& c : ext)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return ext == ".kicad_pcb" || ext == ".kicad_pro" || ext == ".hr" || ext == ".dsn";
}

// Only validated text (no control characters) or the empty selection.
std::string quote(std::string_view text) {
    std::string out = "\"";
    for (char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + '"';
}

template<class Callback, class Format>
Check inspect(const Callback& callback, const char* unavailable, Format format) {
    if (!callback) return {Status::Neutral, unavailable};
    try {
        return format(callback());
    } catch (const std::exception& e) {
        return {Status::Attention, e.what()};
    }
}

Check plugin(const std::function<Check()>& callback) {
    return inspect(callback, "Enable the KiCad API in Preferences > Plugins.",
                   [](Check result) { return result; });
}

}  // namespace

void GuiOnboardingWizard::open_tutorial(const Host& host, Track track) {
    if (!visible() || step_ != Step::Project) return;
    leave_tutorial();
    try {
        tutorial_.emplace(host.tutorial_workspace, track);
        track_ = track;
    } catch (const std::exception& e) {
        project_error_ = e.what();
    }
}

void GuiOnboardingWizard::run_lesson(GuiTutorialEngine::Action action, bool native) {
    project_error_.clear();
    try {
        if (!tutorial_ || !tutorial_->apply(action, native))
            project_error_ = "Check the project files. Try the indicated step again.";
    } catch (const std::exception& e) {
        project_error_ = e.what();
    }
}

void GuiOnboardingWizard::leave_tutorial() {
    track_.reset();
    tutorial_.reset();
    project_error_.clear();
}

void GuiOnboardingWizard::next() {
    if (track_) return;
    if (visible()) step_ = step_ == Step::Tools ? Step::Project : Step::Agents;
}

void GuiOnboardingWizard::back() {
    if (track_) return leave_tutorial();
    pending_config_.clear();
    mcp_status_ = {};
    if (visible()) step_ = step_ == Step::Agents ? Step::Project : Step::Tools;
}

void GuiOnboardingWizard::skip() {
    if (track_) leave_tutorial();
    if (visible()) dismissed_ = true;
}

void GuiOnboardingWizard::finish() {
    if (visible() && step_ == Step::Agents) completed_ = true;
}

void GuiOnboardingWizard::reopen_from_help() {
    leave_tutorial();
    step_ = Step::Tools;
    completed_ = dismissed_ = probed_ = false;
    checks_ = {};
    pending_config_.clear();
    mcp_status_ = {};
}

void GuiOnboardingWizard::probe_versions(const Host& host) {
    checks_.kicad = inspect(host.kicad_version, "Check that kicad-cli is on PATH.", [](std::string v) {
        if (v == "checking") return Check{Status::Neutral, "Checking KiCad..."};
        const auto prefix = std::to_string(kKiCadMajor) + ".";
        const bool ready = v.starts_with(prefix) && v.size() > prefix.size() &&
                           v[prefix.size()] >= '0' && v[prefix.size()] <= '9';
        if (ready) return Check{Status::Ready, "kicad-cli " + v};
        return Check{Status::Attention, (v.empty() ? "" : "Found " + v + ". ") + "Add KiCad 10 to PATH."};
    });
    checks_.ngspice = inspect(host.ngspice_version, "Optional for circuit simulation.", [](std::string v) {
        if (v == "checking") return Check{Status::Neutral, "Checking ngspice..."};
        if (v.empty()) return Check{Status::Neutral, "Add ngspice to PATH to simulate circuits."};
        return Check{Status::Ready, "Version " + v + " for circuit simulation"};
    });
}

void GuiOnboardingWizard::probe(const Host& host) {
    if (!visible() || probed_) return;
    probed_ = true;
    probe_versions(host);
    checks_.devices = inspect(host.devices, "Check local hardware in Local AI.", [](const Devices& d) {
        const auto rec = ai::recommend(d.hardware);
        const auto gpu = d.hardware.gpu_vendor.empty() ? "GPU unknown" : "GPU " + d.hardware.gpu_vendor;
        const auto npu = d.npu.empty() ? "NPU unknown" : d.npu.starts_with("NPU") ? d.npu : "NPU " + d.npu;
        constexpr const char* tiers[] = {"AI off", "Lite", "Fast", "Pro", "Expert"};
        return Check{rec.tier == ai::Tier::Tier0_Disabled ? Status::Neutral : Status::Ready,
                     gpu + "  /  " + npu + "  /  Recommended: " + tiers[static_cast<unsigned>(rec.tier)]};
    });
    checks_.pack = inspect(host.installed_pack, "Import a trusted .hrpack in Local AI.", [](std::string pack) {
        if (pack.empty()) return Check{Status::Neutral, "Import a trusted .hrpack in Local AI."};
        // An installed name is not evidence of a signature or a running worker.
        return Check{Status::Neutral, "Pack found. Check it in Local AI."};
    });
    checks_.self_test = {Status::Neutral, "Run the optional test with an installed pack."};
    checks_.ipc = plugin(host.ipc_status);
}

void GuiOnboardingWizard::run_self_test(const Host& host) {
    if (!visible() || step_ != Step::Tools) return;
    checks_.self_test = inspect(host.self_test, "Enable a local pack first.", [](const ai::SelfTestReport& r) {
        for (const auto& p : r.probes) {
            if (p.outcome != ai::Outcome::Pass)
                return Check{Status::Attention, "Check the local AI worker."};
        }
        if (r.outcome == ai::Outcome::Pass && r.probes.size() == 3 &&
            r.probes[0].probe == ai::Probe::Health && r.probes[1].probe == ai::Probe::Grounding &&
            r.probes[2].probe == ai::Probe::Refusal)
            return Check{Status::Ready, "Local AI self-test passed."};
        return Check{Status::Attention, "Check the pack and worker in Local AI."};
    });
}

void GuiOnboardingWizard::register_plugin(const Host& host) {
    if (visible() && step_ == Step::Agents) checks_.ipc = plugin(host.register_ipc);
}

bool GuiOnboardingWizard::choose(const Host& host, Entry entry, std::string_view recent) {
    if (!visible() || step_ != Step::Project) return false;
    project_error_.clear();
    if (!host.choose_project) {
        project_error_ = "Open a project from the workspace after setup.";
        return false;
    }
    if (entry == Entry::Recent && !project_path(recent)) {
        project_error_ = "Choose a local KiCad project.";
        return false;
    }
    try {
        auto path = host.choose_project(entry, entry == Entry::Recent ? recent : std::string_view{});
        if (!path) return false;
        if (!project_path(*path)) {
            project_error_ = "Select a local .kicad_pcb, .kicad_pro, .hr or .dsn file.";
            return false;
        }
        project_ = std::move(*path);
        return true;
    } catch (const std::exception& e) {
        project_error_ = e.what();
        return false;
    }
}

std::string GuiOnboardingWizard::save_state_json() const {
    return std::string("{\"schema_version\":1,\"completed\":") + (completed_ ? "true" : "false") +
           ",\"dismissed\":" + (dismissed_ ? "true" : "false") +
           ",\"last_step\":" + std::to_string(static_cast<int>(step_)) +
           ",\"selected_project_path\":" + quote(project_) +
           (track_ ? (*track_ == Track::FirstBoard ? ",\"tutorial\":\"board\"" : ",\"tutorial\":\"spice\"") : "") + "}";
}

bool GuiOnboardingWizard::load_state_json(std::string_view json, std::string& error) {
    using Value = detail::JsonValue;
    using Kind = Value::Kind;
    error.clear();
    if (json.size() > 256 * 1024) {
        error = "Onboarding state exceeds 256 KiB.";
        return false;
    }
    Value doc;
    if (!detail::StrictJsonParser(json).parse(doc, error)) return false;
    const auto field = [&](const char* key, Kind kind) -> const Value* {
        const auto it = doc.obj_val.find(key);
        return it != doc.obj_val.end() && it->second.kind == kind ? &it->second : nullptr;
    };
    const auto* version = field("schema_version", Kind::Number);
    const auto* done = field("completed", Kind::Bool);
    const auto* skipped = field("dismissed", Kind::Bool);
    const auto* step = field("last_step", Kind::Number);
    const auto* path = field("selected_project_path", Kind::String);
    const auto* lesson = field("tutorial", Kind::String);
    if (doc.obj_val.size() != (lesson ? 6u : 5u) || !version || !version->is_int || version->int_val != 1 ||
        !done || !skipped || !step || !step->is_int || step->int_val < 1 || step->int_val > 3 ||
        (lesson && (step->int_val != 2 || skipped->bool_val ||
                    (lesson->str_val != "board" && lesson->str_val != "spice"))) ||
        (done->bool_val && (skipped->bool_val || step->int_val != 3)) ||
        !path || (!path->str_val.empty() && !project_path(path->str_val))) {
        error = "Invalid onboarding fields or unsupported schema.";
        return false;
    }
    reopen_from_help();
    completed_ = done->bool_val;
    dismissed_ = skipped->bool_val;
    step_ = static_cast<Step>(step->int_val);
    project_ = path->str_val;
    if (lesson) track_ = lesson->str_val == "board" ? Track::FirstBoard : Track::Spice;
    return true;
}

std::string GuiOnboardingWizard::mcp_config_json(const Host& host) const {
    const auto root = project_.empty() ? host.workspace : project_.substr(0, separator(project_));
    if (!local_path(root) || !local_path(host.server_script) ||
        host.server_script.substr(separator(host.server_script) + 1) != "hyperroute_mcp_server.py" ||
        !local_path(host.python)) return {};
    for (const auto* path : {&host.python, &host.server_script, &root}) {
        const auto tail = path->substr(path->front() == '/' ? 1 : 3);
        if (tail.find_first_of(":%$") != tail.npos || tail.find("//") != tail.npos ||
            tail.find("\\\\") != tail.npos) return {};
    }
    // The compact, read-only catalogue is the server default. Scope it to the
    // selected project directory and pass separate argv entries, never a shell.
    // Never offer a drive or filesystem root as the agent workspace.
    const auto first = root.front() == '/' ? 1u : 3u;
    const auto delimiters = root.front() == '/' ? "/" : "/\\";
    if (root.find_first_not_of(delimiters, first) == std::string::npos) return {};
    for (auto start = static_cast<std::size_t>(first); start < root.size();) {
        const auto end = root.find_first_of(delimiters, start);
        const auto part = std::string_view(root).substr(start, end - start);
        if (part == "." || part == "..") return {};
        if (end == root.npos) break;
        start = end + 1;
    }
    return "{\"mcpServers\":{\"hyperroute\":{\"command\":" + quote(host.python) +
           ",\"args\":[\"-I\",\"-S\",\"-B\"," + quote(host.server_script) + ",\"--project\"," +
           quote(root) + ",\"--compact\",\"--read-only\"]}}}";
}

void GuiOnboardingWizard::start_mcp(const Host& host) {
    const auto config = mcp_config_json(host);
    if (!visible() || step_ != Step::Agents || config.empty() || !host.mcp_probe ||
        host.mcp_probe->is_running()) return;
    const auto root = project_.empty() ? host.workspace : project_.substr(0, separator(project_));
    const auto bridge = gui_path(host.server_script).parent_path().parent_path() /
                        "kicad_plugin/hyperroute_ipc/mcp_onboarding_bridge.py";
    pending_config_.clear();
    if (!host.mcp_probe->start(host.python, {"-I", "-S", "-B", gui_path_text(bridge), root})) {
        mcp_status_ = {Status::Attention, "Cannot start the local MCP check."};
        return;
    }
    pending_config_ = config;
    mcp_status_ = {Status::Neutral, "Check in progress..."};
}

std::string GuiOnboardingWizard::poll_mcp(const Host& host) {
    if (pending_config_.empty() || !host.mcp_probe || host.mcp_probe->is_running()) return {};
    const auto config = std::exchange(pending_config_, {});
    const auto result = host.mcp_probe->snapshot();
    detail::JsonValue tokens;
    std::string error;
    if (!visible() || step_ != Step::Agents || config != mcp_config_json(host) ||
        result.status != GuiRunStatus::Finished || result.exit_code || result.lines.size() != 1 ||
        !detail::StrictJsonParser(result.lines.front()).parse(tokens, error) ||
        !tokens.is_int || tokens.int_val <= 0 || tokens.int_val >= 2000) {
        mcp_status_ = {Status::Attention, "MCP check failed. Check Python and the project folder."};
        return {};
    }
    mcp_status_ = {Status::Ready, "Verified local stdio. Discovery uses " +
                   std::to_string(tokens.int_val) + " estimated tokens."};
    return config;
}

#ifdef KR_HAS_IMGUI
namespace {

ImVec4 color(const GuiColor& c) { return {c.r, c.g, c.b, c.a}; }

void label(const char* text, ImFont* font) {
    if (font) ImGui::PushFont(font);
    ImGui::TextUnformatted(text);
    if (font) ImGui::PopFont();
}

void note(const std::string& text, const GuiColor& ink) {
    ImGui::PushStyleColor(ImGuiCol_Text, color(ink));
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

void readiness(const GuiThemeTokens& t, ImFont* bold, const char* name, const Check& check) {
    const bool ok = check.status == Status::Ready;
    const bool warn = check.status == Status::Attention;
    const auto& fg = ok ? t.status_ok_fg : warn ? t.status_warn_fg : t.text_secondary;
    const auto& bg = ok ? t.status_ok_bg : warn ? t.status_warn_bg : t.button_bg;
    const char* badge = ok ? "Ready" : warn ? "Check" : "Optional";
    const auto size = ImGui::CalcTextSize(badge);
    const float pad = ImGui::GetFontSize() * 0.65f;
    const auto start = ImGui::GetCursorScreenPos();
    const float right = start.x + ImGui::GetContentRegionAvail().x;
    const float left = right - size.x - 2 * pad;
    label(name, bold);
    if (ImGui::GetItemRectMax().x + pad < left) {
        auto* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled({left, start.y - 3}, {right, start.y + size.y + 3},
                            ImGui::GetColorU32(color(bg)), t.radius_pill);
        draw->AddText({left + pad, start.y}, ImGui::GetColorU32(color(fg)), badge);
    } else {
        ImGui::TextColored(color(fg), "%s", badge);
    }
    note(check.detail, t.text_secondary);
}

void tools_page(Wizard& w, const Wizard::Host& host, const GuiThemeTokens& t, ImFont* bold) {
    const auto& c = w.checks();
    readiness(t, bold, "KiCad 10", c.kicad);
    ImGui::Separator();
    readiness(t, bold, "ngspice", c.ngspice);
    ImGui::Separator();
    if (host.local_ai_setup) {
        host.local_ai_setup();
        return;
    }
    readiness(t, bold, "Local hardware", c.devices);
    ImGui::Separator();
    readiness(t, bold, "Local AI pack", c.pack);
    ImGui::Separator();
    readiness(t, bold, "Self-test", c.self_test);
    ImGui::BeginDisabled(!host.self_test);
    if (ImGui::Button("Run local self-test")) w.run_self_test(host);
    ImGui::EndDisabled();
}

void practice_board(const GuiTutorialEngine& lesson, const GuiThemeTokens& t) {
    const auto& board = lesson.board();
    if (board.schematic.empty()) return;
    const auto ink = ImGui::GetColorU32(color(t.text_primary));
    const auto accent = ImGui::GetColorU32(color(t.accent_primary));
    const auto origin = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x;
    const float scale = std::min(width / 22, ImGui::GetFontSize());
    auto* draw = ImGui::GetWindowDrawList();
    auto point = [&](double x, double y) {
        return ImVec2(origin.x + width / 2 + scale * static_cast<float>(x),
                      origin.y + scale * static_cast<float>(5 + y));
    };
    if (!lesson.view().empty()) {
        const auto& vertices = lesson.view();
        // Each bit selects one axis of the fitted box. Join adjacent corners.
        auto vertex = [&](std::size_t i) {
            const auto [x, y] = vertices[i];
            return point(x / 1e6 - 5, y / 1e6 - 52.5);
        };
        for (std::size_t i = 0; i < vertices.size(); ++i)
            for (unsigned bit : {1u, 2u, 4u})
                if (!(i & bit)) draw->AddLine(vertex(i), vertex(i | bit), ink, 1.5f);
        draw->AddText(point(-9, -4.5), ink, "R1   0.5 mm");
        draw->AddText(point(2, 4), ink, "C1   1.0 mm");
    } else if (!board.pcb.entities.empty()) {
        for (const auto& [id, part] : board.pcb.entities) {
            const auto& r = part.box;
            draw->AddRectFilled(point(r.x0 / 1e6 - 55, r.y0 / 1e6 - 50),
                                point(r.x1 / 1e6 - 55, r.y1 / 1e6 - 50), part.net == "V" ? ink : accent);
        }
    } else {
        draw->AddRect(point(-5.5, -1.5), point(-4.5, 1.5), ink, 0, 0, 2);
        for (int side : {-1, 1}) {
            draw->AddLine(point(4, .4 * side), point(6, .4 * side), ink, 2);
            draw->AddLine(point(-5, 1.5 * side), point(-5, 3 * side), ink, 2);
            draw->AddLine(point(5, .4 * side), point(5, 3 * side), ink, 2);
            if (!board.wires.empty()) draw->AddLine(point(-5, 3 * side), point(5, 3 * side), accent, 2);
        }
    }
    ImGui::Dummy({width, scale * 11});
}

void waveforms(const GuiTutorialEngine& lesson) {
    using tutorial::Probe;
    if (lesson.completed() > 1) ImGui::TextUnformatted(lesson.native() ? "Native SPICE" : "ngspice");
    for (auto probe : {Probe::AC, Probe::Transient}) {
        const auto& wave = lesson.spice().samples(probe);
        if (wave.empty()) continue;
        const bool ac = probe == Probe::AC;
        const auto value = tutorial::crossing(probe, wave);
        if (ac) ImGui::Text("OUT at -3 dB    %.2f Hz", value);
        else ImGui::Text("OUT at 63.2%%    %.3f us", value * 1e6);
        // Plot samples in axis order. Use the real time or frequency in the probe.
        auto samples = wave.data();
        ImGui::PlotLines(ac ? "##AC" : "##Transient", [](void* data, int i) {
            return static_cast<float>((*static_cast<const tutorial::Sample**>(data))[i].value);
        }, &samples, static_cast<int>(wave.size()), 0, nullptr, 0, 1,
        {ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 4});
        if (ImGui::IsItemHovered()) {
            const float fraction = (ImGui::GetMousePos().x - ImGui::GetItemRectMin().x) / ImGui::GetItemRectSize().x;
            const auto& sample = wave[static_cast<std::size_t>(std::clamp(fraction, 0.f, 1.f) * static_cast<float>(wave.size() - 1))];
            ImGui::SetTooltip("%.4g %s    %.5f V", ac ? sample.axis : sample.axis * 1e6, ac ? "Hz" : "us", sample.value);
        }
    }
}

void tutorial_page(Wizard& w, const GuiThemeTokens& t, ImFont* bold) {
    const auto& session = *w.tutorial();
    const bool board = session.track() == Wizard::Track::FirstBoard;
    label(board ? "Build Your First Board" : "Offline SPICE Quick-Start", bold);
    if (session.stale()) note("The saved files changed. Repeat the first unverified step.", t.status_warn_fg);
    if (const auto* lesson = session.lesson()) {
        ImGui::Text("%d / %d    %s", static_cast<int>(session.completed()) + 1, board ? 9 : 3, session.prompt().data());
        note(lesson->instruction, t.text_secondary);
        if (ImGui::Button(lesson->button)) w.run_lesson(lesson->action);
        if (lesson->action == GuiTutorialEngine::Action::Ac && ImGui::Button("Use native SPICE"))
            w.run_lesson(lesson->action, true);
    } else {
        note(board ? "All nine checks passed. Open copper.svg to see the export."
                   : "Both probes passed the 0.1% limit.", t.status_ok_fg);
    }
    if (!w.project_error().empty()) note(w.project_error(), t.status_warn_fg);
    if (board) practice_board(session, t);
    else waveforms(session);
    const auto path = session.directory().u8string();
    note(std::string(path.begin(), path.end()), t.text_secondary);
}

bool project_page(Wizard& w, const Wizard::Host& host, const GuiThemeTokens& t, ImFont* bold) {
    if (!host.tutorial_workspace.empty()) {
        label("Offline tutorials", bold);
        if (ImGui::Button("Build Your First Board")) w.open_tutorial(host, Wizard::Track::FirstBoard);
        if (ImGui::Button("Offline SPICE Quick-Start")) w.open_tutorial(host, Wizard::Track::Spice);
        ImGui::Separator();
    }
    using Entry = Wizard::Entry;
    const auto option = [&](Entry entry, const char* action, const char* detail) {
        const float width = 12 * ImGui::GetFontSize();
        const bool inline_note = ImGui::GetContentRegionAvail().x > 2 * width;
        if (ImGui::Button(action, {std::min(width, ImGui::GetContentRegionAvail().x), 0}))
            w.choose(host, entry);
        if (inline_note) {
            ImGui::SameLine(0, t.spacing_md);
            ImGui::AlignTextToFramePadding();
        }
        note(detail, t.text_secondary);
    };
    ImGui::BeginDisabled(!host.choose_project);
    option(Entry::Open, "Open existing", "Choose a KiCad board or project, .hr or .dsn.");
    option(Entry::Import, "Import project", "Convert a local EasyEDA design. Check conversion_report.json for missing parts and rules.");
    option(Entry::Starter, "Start a design", "Open a new working copy of the demo board.");
    ImGui::EndDisabled();
    ImGui::Separator();
    label("Recent projects", bold);
    bool any = false;
    std::string selected;
    for (const auto& path : host.recent_projects) {
        if (!project_path(path)) continue;
        any = true;
        ImGui::PushID(path.c_str());
        ImGui::BeginDisabled(!host.choose_project);
        const auto name = path.substr(separator(path) + 1);
        if (ImGui::Selectable(name.c_str(), path == w.project(), ImGuiSelectableFlags_NoAutoClosePopups))
            selected = path;
        if (ImGui::IsItemHovered() || ImGui::IsItemFocused()) ImGui::SetTooltip("%s", path.c_str());
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    // Opening a project may reorder the host's recent list.
    const bool picked_recent = !selected.empty() && w.choose(host, Entry::Recent, selected);
    if (!any) note("Projects you open will appear here.", t.text_secondary);
    ImGui::Separator();
    if (!host.choose_project) note("Open a project from the workspace after setup.", t.text_secondary);
    if (!w.project_error().empty()) note(w.project_error(), t.status_warn_fg);
    if (!w.project().empty()) note("Selected: " + w.project(), t.accent_subtle_fg);
    return picked_recent;
}

void agents_page(Wizard& w, const Wizard::Host& host, const GuiThemeTokens& t, ImFont* bold) {
    readiness(t, bold, "KiCad 10 IPC plugin", w.checks().ipc);
    ImGui::BeginDisabled(!host.register_ipc);
    if (ImGui::Button("Register plugin")) w.register_plugin(host);
    ImGui::EndDisabled();
    ImGui::Separator();
    label("Offline MCP client", bold);
    note("Compact discovery  /  Read-only  /  Local stdio", t.text_secondary);
    const auto config = w.mcp_config_json(host);
    if (!config.empty()) {
        if (w.project().empty()) note("Read-only workspace: " + host.workspace, t.text_secondary);
        ImGui::BeginDisabled(!host.mcp_probe || host.mcp_probe->is_running());
        if (ImGui::Button("Verify and copy configuration")) w.start_mcp(host);
        ImGui::EndDisabled();
        if (const auto verified = w.poll_mcp(host); !verified.empty())
            ImGui::SetClipboardText(verified.c_str());
        if (!w.mcp_status().detail.empty())
            note(w.mcp_status().detail, w.mcp_status().status == Status::Attention ? t.status_warn_fg : t.text_secondary);
    } else {
        note(w.project().empty() ? "Go back and select a project to generate the configuration."
                                 : "Check the local server path and choose a dedicated project folder.", t.text_secondary);
    }
    ImGui::Separator();
    label("Routing workspace", bold);
    note(w.project().empty() ? "Choose a board after setup." : w.project(), t.text_secondary);
}

}  // namespace

void draw_onboarding_wizard(Wizard& w, const Wizard::Host& host, const GuiThemeTokens& t,
                            ImFont* title, ImFont* bold) {
    using Step = Wizard::Step;
    if (!w.visible()) return;
    if (w.tutorial_track() && !w.tutorial()) w.open_tutorial(host, *w.tutorial_track());
    w.probe(host);
    constexpr const char* popup = "HyperRoute setup###kr_onboarding";
    if (!ImGui::IsPopupOpen(popup)) ImGui::OpenPopup(popup);
    const auto* view = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize();
    const float gap = t.spacing_sm;
    const float width = std::min(48 * em, view->WorkSize.x - 2 * gap);
    const float height = std::min(37 * em, view->WorkSize.y - 2 * gap);
    ImGui::SetNextWindowPos(view->GetWorkCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({width, height});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {t.spacing_lg, t.spacing_lg});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, t.radius_card);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, t.radius_card);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, t.radius_control);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {em, 0.6f * em});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {gap, gap});
    ImGui::PushStyleColor(ImGuiCol_Text, color(t.text_primary));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, color(t.canvas_bg));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, color(t.card_bg));
    ImGui::PushStyleColor(ImGuiCol_Border, color(t.border_default));
    ImGui::PushStyleColor(ImGuiCol_Separator, color(t.border_default));
    ImGui::PushStyleColor(ImGuiCol_NavCursor, color(t.focus_ring));
    ImGui::PushStyleColor(ImGuiCol_Button, color(t.button_bg));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color(t.button_hover_bg));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, color(t.button_active_bg));
    ImGui::PushStyleColor(ImGuiCol_Header, color(t.accent_subtle_bg));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, color(t.button_hover_bg));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, color(t.button_active_bg));
    constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                           ImGuiWindowFlags_NoSavedSettings;
    if (ImGui::BeginPopupModal(popup, nullptr, flags)) {
        if (ImGui::IsWindowAppearing()) ImGui::SetNavCursorVisible(true);
        const auto step = w.step();
        const int index = static_cast<int>(step) - 1;
        const bool last = step == Step::Agents;
        const bool narrow = width < 28 * em;
        const bool learning = w.tutorial() != nullptr;
        const char* primary = learning ? "Return to setup" : !last ? "Next" : narrow ? "Finish" : "Open workspace";
        const float full = ImGui::GetContentRegionAvail().x;
        ImGui::TextColored(color(t.accent_subtle_fg), "HYPERROUTE    /    STEP %d OF 3", index + 1);
        const auto p = ImGui::GetCursorScreenPos();
        const float segment = (full - 2 * gap) / 3;
        for (int i = 0; i < 3; ++i) {
            const float x = p.x + static_cast<float>(i) * (segment + gap);
            const auto& bar = i <= index ? t.accent_primary : t.border_default;
            ImGui::GetWindowDrawList()->AddRectFilled({x, p.y}, {x + segment, p.y + 4},
                                                      ImGui::GetColorU32(color(bar)), 2);
        }
        ImGui::Dummy({0, gap});
        constexpr const char* headings[] = {"Tools & Local AI", "Your Project", "Agents & Editor Link"};
        constexpr const char* intro[] = {"Checks run on this device. Nothing is downloaded.",
                                         "Choose a starting point now or continue without a project.",
                                         "Both connections are optional. Your files stay on this device."};
        label(learning ? "Practice project" : headings[index], title);
        if (!learning && height > 25 * em) note(intro[index], t.text_secondary);
        ImGui::Spacing();
        const float body = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeight() - 2 * gap;
        bool focus_primary = false;
        ImGui::PushID(learning ? 3 + static_cast<int>(w.tutorial()->completed()) : index);
        if (ImGui::BeginChild("content", {0, std::max(em, body)},
                              ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened)) {
            // Navigation can remove the focused control, as can opening a recent file.
            focus_primary = ImGui::IsWindowAppearing();
            if (step == Step::Tools) tools_page(w, host, t, bold);
            if (learning) tutorial_page(w, t, bold);
            else if (step == Step::Project && project_page(w, host, t, bold)) focus_primary = true;
            if (last) agents_page(w, host, t, bold);
        }
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::Spacing();
        if (ImGui::Button("Skip") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) w.skip();
        ImGui::SameLine();
        const float button = ImGui::CalcTextSize(primary).x + 3 * em;
        const float back = ImGui::CalcTextSize("Back").x + 2 * em;
        const float right = full + ImGui::GetStyle().WindowPadding.x;
        if (step != Step::Tools && !learning) {
            ImGui::SetCursorPosX(right - button - gap - back);
            if (ImGui::Button("Back")) w.back();
            ImGui::SameLine();
        }
        ImGui::SetCursorPosX(right - button);
        ImGui::PushStyleColor(ImGuiCol_Text, color(t.text_on_accent));
        ImGui::PushStyleColor(ImGuiCol_Button, color(t.accent_primary));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, color(t.accent_primary_hover));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, color(t.accent_primary_active));
        if (focus_primary) ImGui::SetKeyboardFocusHere();
        if (ImGui::Button(primary, {button, 0})) {
            if (learning) w.leave_tutorial();
            else if (last) w.finish();
            else w.next();
        }
        ImGui::SetItemDefaultFocus();
        ImGui::PopStyleColor(4);
        if (!w.visible()) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(12);
    ImGui::PopStyleVar(6);
}
#endif

}  // namespace kr
