// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_studio.hpp"
#include "gui_dialogs.hpp"
#include "gui_runner.hpp"
#include <algorithm>

namespace kr {
GuiStudio::GuiStudio() {
    shot.width = 480;
    shot.height = 270;
    shot.bits = 16;
}
GuiStudio::~GuiStudio() { close(); }
void GuiStudio::close() {
    dock_.cancel();
    request_.reset();
    texture_ = 0;
    samples_ = 0;
    revision_ = 0;
}
void GuiStudio::restart(std::optional<Vec2> focus) {
    dock_.configure(shot);
    request_ = std::make_shared<Request>();
    request_->job = dock_.request();
    request_->job.shot = shot;
    request_->focus = focus;
    samples_ = 0;
    texture_ = 0;
    status_ = "Preparing preview";
}
void GuiStudio::save(bool four_k, std::filesystem::path file) {
    dock_.configure(shot);
    request_ = std::make_shared<Request>();
    request_->job = dock_.request();
    request_->job.shot = dock_.still(four_k).shot;
    request_->job.shot.spp = 256;
    request_->file = std::move(file);
    status_ = "Rendering still at 256 samples per pixel";
}
std::string GuiStudio::render(Request& request, const GuiSnapshot& snapshot,
                              const std::filesystem::path& folder) {
    auto job = request.job;
    StudioModelRoots roots;
    roots.project = folder;
    if (job.cancelled()) return {};
    auto board = read_kicad_pcb(snapshot.design->board, UnknownBoardToken::Preserve);
    auto scene = studio_scene(board, roots, job.shot);
    if (job.cancelled()) return {};
    bool gpu = false;
    if (!request.file.empty()) {
        auto image = studio_trace(scene, job, gpu);
        if (job.cancelled()) return {};
        studio_filter(image, job.shot.filter, job.cancelled);
        if (job.cancelled()) return {};
        studio_save(image, job.shot, request.file, job.cancelled);
        return "Saved " + gui_path_text(request.file);
    }
    StudioDock accumulation;
    accumulation.configure(job.shot);
    bool missed = request.focus && !accumulation.focus(scene.bounds, scene.parts, *request.focus, scene.board.triangles);
    for (unsigned i = 1; i <= job.shot.spp; ++i) {
        auto batch = accumulation.request();
        batch.cancelled = job.cancelled;
        if (job.cancelled() || !accumulation.present(batch, studio_trace(scene, batch, gpu))) return {};
        auto frame = std::make_shared<Preview>();
        frame->samples = i;
        frame->gpu = gpu;
        frame->focus_um = batch.shot.focus_um;
        auto& image = accumulation.frame();
        StudioAov filtered;
        if (i == job.shot.spp && job.shot.filter != StudioFilter::None) {
            filtered = image;
            studio_filter(filtered, job.shot.filter, job.cancelled);
        }
        if (job.cancelled()) return {};
        frame->rgba.reserve(image.radiance.size() * 4);
        for (auto rgb : filtered.radiance.empty() ? image.radiance : filtered.radiance) {
            auto c = studio_tone(rgb, job.shot.tone);
            for (double x : {c.x, c.y, c.z}) frame->rgba.push_back(std::uint8_t(std::lround(x * 255)));
            frame->rgba.push_back(255);
        }
        std::lock_guard lock(request.mutex);
        request.latest = std::move(frame);
    }
    return missed ? "No surface at that point. Select the board or a part." : "Preview complete";
}
void GuiStudio::update(const GuiDocument& doc) {
    if (doc.path().empty()) {
        close();
        status_ = "Open a board in Quick Start or Local Board.";
        return;
    }
    if (revision_ != doc.revision()) {
        revision_ = doc.revision();
        shot.focus_um = 0;
        restart();
    }
    if (worker_.valid() && worker_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        try {
            auto message = worker_.get();
            if (active_ == request_) status_ = message;
        } catch (const std::exception& e) {
            if (active_ == request_) status_ = e.what();
        }
    }
    if (!request_) return;
    if (!worker_.valid() && active_ != request_) {
        active_ = request_;
        worker_ = std::async(std::launch::async, [r = active_, snapshot = doc.snapshot(),
                                                  folder = doc.path().parent_path()] {
            return render(*r, snapshot, folder);
        });
    }
    std::shared_ptr<Preview> frame;
    {
        std::lock_guard lock(request_->mutex);
        frame.swap(request_->latest);
    }
    if (frame) {
        samples_ = frame->samples;
        shot.focus_um = frame->focus_um;
        if (samples_ < shot.spp) status_ = frame->gpu ? "Metal preview" : "CPU preview";
        if (upload) texture_ = upload(shot.width, shot.height, frame->rgba.data());
    }
}

void GuiStudio::draw(const GuiDocument& doc) {
    update(doc);
    if (doc.path().empty()) {
        ImGui::TextWrapped("%s", status_.c_str());
        return;
    }
    float width = ImGui::GetContentRegionAvail().x;
    bool columns = width > 43 * ImGui::GetFontSize();
    float panel = columns ? 19 * ImGui::GetFontSize() : width;
    ImGui::BeginGroup();
    if (ImGui::Button("Restart preview")) restart();
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) {
        dock_.cancel();
        request_.reset();
        status_ = "Cancelled";
    }
    ImGui::Spacing();
    ImGui::PushItemWidth(panel * .59f);
    auto combo = [](const char* label, auto& value, const char* names) {
        int index = int(value);
        if (!ImGui::Combo(label, &index, names)) return false;
        value = static_cast<std::remove_reference_t<decltype(value)>>(index);
        return true;
    };
    bool camera = combo("Camera", shot.preset, "Hero macro\0Studio\0Iso\0Top\0Bottom\0");
    float focal = float(shot.focal_mm), stop = float(shot.f_stop);
    camera |= ImGui::SliderFloat("Lens", &focal, 35, 105, "%.1f mm");
    if (camera) {
        shot.focal_mm = focal;
        shot.focus_um = 0;
    }
    bool changed = camera;
    if (ImGui::SliderFloat("Aperture", &stop, 1.8f, 16, "f/%.1f")) {
        shot.f_stop = std::clamp(double(stop), 1.8, 16.);
        changed = true;
    }
    if (ImGui::Button("Reset focus")) {
        shot.focus_um = 0;
        changed = true;
    }
    ImGui::SameLine();
    if (shot.focus_um) ImGui::Text("%.2f mm", shot.focus_um * .001);
    else ImGui::TextUnformatted("Board centre");
    ImGui::Spacing();
    changed |= combo("Mask", shot.colour, "Green\0Matte black\0White\0Blue\0Red\0Purple\0");
    changed |= combo("Finish", shot.finish, "ENIG\0HASL\0Immersion silver\0OSP\0");
    changed |= combo("Lighting", shot.rig, "Softbox\0Rim\0Overcast\0");
    changed |= combo("Stage", shot.stage, "Cutting mat\0Aluminium\0Walnut\0Sweep\0");
    if (shot.stage == StudioStage::DarkCuttingMat) changed |= ImGui::Checkbox("Corner emblem", &shot.emblem);
    changed |= combo("Tone", shot.tone, "AgX\0ACES\0");
    changed |= combo("Filter", shot.filter, "Off\0Local\0OIDN\0");
    int spp = int(shot.spp);
    if (ImGui::SliderInt("Samples", &spp, 16, 64)) {
        shot.spp = unsigned(std::clamp(spp, 16, 64));
        changed = true;
    }
    bool deep = shot.bits == 16;
    if (ImGui::Checkbox("16-bit PNG", &deep)) {
        shot.bits = deep ? 16 : 8;
        changed = true;
    }
    changed |= ImGui::Checkbox("Use GPU if available", &shot.accelerate);
    ImGui::PopItemWidth();
    if (changed) restart();
    ImGui::Spacing();
    auto export_still = [&](bool four_k) {
        if (!ImGui::Button(four_k ? "Export 4K" : "Export 2K")) return;
        auto path = doc.path();
        path.replace_extension(four_k ? ".4k.png" : ".2k.png");
        std::string selected;
        if (gui_pick_path_dialog(GuiDialogMode::SaveFile, "Save Studio Still", "PNG (*.png);;EXR (*.exr)",
                                 gui_path_text(path), selected) && !selected.empty())
            save(four_k, gui_path(selected));
    };
    export_still(false);
    ImGui::SameLine();
    export_still(true);
    ImGui::EndGroup();
    if (columns) ImGui::SameLine(panel);
    ImGui::BeginGroup();
    float w = std::max(1.f, ImGui::GetContentRegionAvail().x);
    ImVec2 size{w, w * shot.height / shot.width};
    if (texture_) {
        auto origin = ImGui::GetCursorScreenPos();
        ImGui::Image(texture_, size);
        if (ImGui::IsItemClicked()) {
            auto mouse = ImGui::GetMousePos();
            restart(Vec2{std::floor((mouse.x - origin.x) * shot.width / size.x),
                         std::floor((mouse.y - origin.y) * shot.height / size.y)});
        }
    }
    ImGui::TextWrapped("%s", status_.c_str());
    ImGui::Text("Preview %u / %u samples. Click a surface to focus.", samples_, shot.spp);
    ImGui::EndGroup();
}
} // namespace kr
