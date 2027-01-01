// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_pcb.hpp"
#include "kr/gui_schematic.hpp"

namespace kr {

// Each index refers to one read-only pair of files. Open replaces all indices together.
class GuiCrossProbe {
public:
    using Pin = std::pair<std::size_t, std::size_t>;  // Sheet and pin
    using Pad = std::pair<std::size_t, std::size_t>;  // Footprint and physical pad
    struct Contact {
        Pin pin;
        Pad pad;
        std::string net;
    };
    enum class Status { Clear, Selected, Absent, Ambiguous };
    using Color = std::uint32_t;  // RGB
    static constexpr Color part_color = 0xffffff;

    void open(const std::filesystem::path& schematic, const GuiDocument* board = nullptr);
    void open(const schematic::Viewer& viewer, const GuiDocument& board);
    void from_pin(Pin pin, bool add = false, bool part = false);
    void from_board(const GuiPcbObject& object, bool add = false);
    void pick_board(Vec2 pixel, bool add, bool active_only = false);
    void pick_sheet(schematic::Point cursor, double tolerance, bool add);
    void zoom_board(Vec2 pixel, double delta) { pcb_.zoom(pixel, delta); }
    void pan_board(Vec2 delta) { pcb_.pan(delta); }
    void fit_board() { pcb_.fit(); }
    void resize(Vec2 size) { pcb_.resize(size); }
    void step(std::string_view name = {});
    void clear();

    schematic::Viewer& viewer() { return viewer_; }
    const GuiPcb& pcb() const { return pcb_; }
    const auto& nets() const { return colors_; }
    const auto& focus() const { return focus_; }
    Status status() const { return status_; }
    std::size_t sheet();
    Color highlight(Pin pin) const;
    Color highlight(const GuiPcbObject& object) const;
    void layer(std::size_t index, bool show);
    bool dim = true;

private:
    struct View {
        std::size_t sheet, active;
        std::vector<bool> visible;
        std::vector<schematic::Camera> cameras;
    };
    void index(const KiCadSExpr& netlist);
    void select(const Contact& contact, bool add, bool part);
    void fail(Status status);
    std::string_view net(const GuiPcbObject& object) const;

    schematic::Viewer viewer_;
    GuiPcb pcb_;
    std::map<Pin, std::vector<Contact>> pins_;
    std::map<Pad, std::optional<Contact>> pads_;
    std::map<std::string, std::vector<Contact>, std::less<>> nets_;
    std::map<std::string, Color, std::less<>> colors_;
    std::optional<Contact> focus_;
    std::optional<View> prior_;
    Status status_ = Status::Clear;
    bool part_ = false;
};

}  // namespace kr
