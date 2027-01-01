// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once
#include "imgui.h"
#include "kr/studio_post_stage.hpp"
#include <future>

namespace kr {
class GuiStudio {
public:
    using Upload = std::function<ImTextureID(unsigned, unsigned, const unsigned char*)>;
    Upload upload;
    StudioShot shot;
    GuiStudio();
    ~GuiStudio();
    void close();
    void draw(const GuiDocument&);
    void restart(std::optional<Vec2> focus = {});
    void save(bool four_k, std::filesystem::path file);
    void update(const GuiDocument&);
    unsigned samples() const { return samples_; }
    const std::string& status() const { return status_; }

private:
    struct Preview {
        std::vector<unsigned char> rgba;
        double focus_um = 0;
        unsigned samples = 0;
        bool gpu = false;
    };
    struct Request {
        StudioBatch job;
        std::optional<Vec2> focus;
        std::filesystem::path file;
        std::mutex mutex;
        std::shared_ptr<Preview> latest;
    };
    StudioDock dock_;
    std::shared_ptr<Request> request_;
    std::future<std::string> worker_;
    std::shared_ptr<Request> active_;
    std::uint64_t revision_ = 0;
    std::string status_;
    unsigned samples_ = 0;
    ImTextureID texture_ = 0;
    static std::string render(Request&, const GuiSnapshot&, const std::filesystem::path&);
};
} // namespace kr
