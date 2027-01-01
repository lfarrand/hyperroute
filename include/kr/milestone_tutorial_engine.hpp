// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/build_replay_callouts.hpp"

#include <filesystem>
#include <string_view>

namespace kr::tutorial {

enum class Track { FirstBoard, Spice };
struct Symbol {
    replay::Nm x_nm{}, y_nm{};
    // Qualified pad ID -> pin direction. Two driving outputs on a net fail ERC.
    std::map<std::string, bool> output;
};
struct Wire {
    std::string a, b, net;
};
struct Model {
    replay::Rect footprint;
    replay::Nm height_nm{};
};

// Host supplies the current design, not completion flags. Retain the evidence
// with the project or regenerate it before resuming on a fresh host.
class FirstBoard {
  public:
    std::map<std::string, Symbol> schematic;
    std::vector<Wire> wires;
    replay::Board pcb;
    std::map<std::string, Model> models;
    std::filesystem::path exported_artwork;
    bool run_erc();
    bool run_drc();
    // Oblique view of the fitted boxes. Returns eight projected vertices per part.
    std::vector<std::pair<double, double>> inspect_3d();
    std::string copper_svg() const;

  private:
    friend class Engine;
    std::string erc_, drc_, view_;
    std::vector<std::string> evidence() const;
};

enum class Probe { AC, Transient };
struct Sample {
    double axis, value;
};
std::string rc_netlist();
double cutoff_hz();
double tau_seconds();
// Linear interpolation at half power or 1 - exp(-1). Throws on invalid traces.
double crossing(Probe, const std::vector<Sample> &);
class Spice {
  public:
    std::string deck;
    // Only the built-in RC deck can run. Never execute user-supplied cards.
    double measure(Probe);
    double measure_native(Probe);
    const std::vector<Sample> &samples(Probe) const;

  private:
    friend class Engine;
    std::vector<Sample> ac_, transient_;
    std::vector<std::string> evidence() const;
};

class Engine {
  public:
    explicit Engine(Track track) : track_(track) {}
    std::size_t active() const { return completed_.size(); }
    std::string_view prompt() const; // Empty on completion.
    bool advance(const FirstBoard &);
    bool advance(const Spice &);
    const auto& hashes() const { return completed_; }
    std::string state_json() const;
    void save(const std::filesystem::path &) const;
    bool resume(const std::filesystem::path &, const FirstBoard &);
    bool resume(const std::filesystem::path &, const Spice &);

  private:
    Track track_;
    std::vector<std::string> completed_;
    bool advance(Track, const std::vector<std::string> &);
    bool restore(const std::filesystem::path &, Track, const std::vector<std::string> &);
};
} // namespace kr::tutorial
