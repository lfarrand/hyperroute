// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/milestone_tutorial_engine.hpp"

namespace kr {

// Each track owns a private practice project. Never use the open user design.
class GuiTutorialEngine {
public:
    using Track = tutorial::Track;
    enum class Action { Place, Wire, Erc, Update, Route, Pour, Drc, Inspect, Export, Load, Ac, Transient };
    struct Lesson {
        Action action;
        const char* instruction;
        const char* button;
    };

    GuiTutorialEngine(const std::filesystem::path& workspace, Track track);
    Track track() const { return track_; }
    const std::filesystem::path& directory() const { return directory_; }
    const Lesson* lesson() const;
    std::size_t completed() const { return engine_.active(); }
    std::string_view prompt() const { return engine_.prompt(); }
    const auto& board() const { return board_; }
    const auto& view() const { return view_; }
    const auto& spice() const { return spice_; }
    bool native() const { return native_; }
    bool stale() const { return stale_; }

    // Refuse a stale command. Check the files again before each edit.
    bool apply(Action action, bool native = false);
    void reload();

private:
    Track track_;
    std::filesystem::path directory_;
    std::string binding_;
    tutorial::Engine engine_;
    tutorial::FirstBoard board_;
    tutorial::Spice spice_;
    std::vector<std::pair<double, double>> view_;
    std::map<std::string, std::string> files_;
    bool native_ = false, stale_ = false;

    bool evaluate(Action action, bool restore);
    bool artifact(const std::string& name, const std::string& bytes, bool restore);
    std::string checkpoint() const;
};

}  // namespace kr
