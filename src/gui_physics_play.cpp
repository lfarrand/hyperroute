// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_physics_play.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace kr::study {
namespace {
Spec preset_spec(Preset preset) {
    Spec s;
    s.parameters = {{"length", {0.01, 0.001, 0.1, Unit::metre, Stage::geometry}},
                    {"cells", {32, 2, 512, Unit::one, Stage::mesh}},
                    {"scale", {1, 0.01, 100, Unit::one, Stage::plots}}};
    s.mesh["cells_per_length"] = "cells";
    s.study["type"] = "stationary";
    s.datasets["preview"] = "solution";
    s.plots["scale"] = "scale";
    s.geometry["size"] = "length";
    switch (preset) {
    case Preset::heat_plate:
        s.geometry["body"] = "square plate";
        s.parameters["power"] = {5, 0, 100, Unit::watt};
        s.materials["plate"] = "copper";
        s.physics["thermal"] = "conduction";
        s.bc = {{"source", "Uniform heat input (power) on top"}, {"sink", "Bottom fixed at 300 K"}};
        s.assumptions = {"Through-thickness conduction, thickness 1 mm, k = 400 W/(m K)",
                         "Energy supplied during one second at steady state"};
        break;
    case Preset::via_stress:
        s.geometry["body"] = "TSV";
        s.parameters["delta_T"] = {40, -100, 200, Unit::kelvin};
        s.materials["via"] = "copper";
        s.physics = {{"solid", "linear elasticity"}, {"thermal", "uniform temperature change"}};
        s.coupling["thermal_strain"] = "thermal to solid";
        s.bc = {{"ends", "Axially clamped ends"}, {"load", "Uniform temperature change (delta_T)"}};
        s.assumptions = {"Uniaxial, radius 25 um, E = 110 GPa, expansion 17 ppm/K"};
        break;
    case Preset::cavity_resonance:
        s.geometry["body"] = "cubic cavity";
        s.parameters["voltage"] = {1, 0, 100, Unit::volt};
        s.materials["fill"] = "vacuum";
        s.physics["em"] = "TE101";
        s.study["type"] = "eigenfrequency";
        s.bc["walls"] = "Perfect conductor, tangential electric field zero";
        s.assumptions = {"Lossless TE101 mode, peak antinode field = voltage / length"};
        break;
    case Preset::coil_proximity:
        s.geometry["body"] = "parallel conductors";
        s.parameters["current"] = {2, 0, 50, Unit::ampere};
        s.materials["wire"] = "copper";
        s.physics["em"] = "magnetostatic";
        s.bc["ends"] = "Equal and opposite currents in adjacent turns";
        s.assumptions = {"Two long thin wires, radius 0.1 mm, spacing length, one metre pair",
                         "External inductance only, neglect end effects"};
        break;
    default:
        throw std::invalid_argument("play.preset");
    }
    return s;
}
} // namespace

PhysicsPlay::PhysicsPlay(Preset preset) : preset_(preset), log_(preset_spec(preset)) {
    refresh({true, true, true, true});
}

std::string PhysicsPlay::hover(const std::string& boundary) const {
    const auto& bc = log_.spec().bc;
    auto it = bc.find(boundary);
    return it == bc.end() ? std::string{} : it->second;
}

void PhysicsPlay::slide(const std::string& name, double value) {
    if (!log_.spec().parameters.contains(name) || !std::isfinite(value) ||
        (name == "cells" && value != std::floor(value)))
        throw std::invalid_argument("play.slider");
    char buf[64];
    auto r = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::general);
    auto patch = R"([{"op":"replace","path":"/parameters/)" + name + R"(/value","value":)" +
                 std::string(buf, r.ptr) + "}]";
    refresh(log_.append(patch).invalidated);
}

void PhysicsPlay::undo() {
    refresh(log_.undo().invalidated);
}

void PhysicsPlay::refresh(Invalidation dirty) {
    const auto& p = log_.spec().parameters;
    if (dirty.geometry) {
        ++evaluations_[0];
        length_m_ = p.at("length").value;
    }
    if (dirty.mesh) {
        ++evaluations_[1];
        readout_.cell_size_m = length_m_ / p.at("cells").value;
    }
    if (dirty.solution) {
        ++evaluations_[2];
        const double l = length_m_;
        auto result = [&](const char* quantity, const char* unit, double value, double energy,
                          double lhs, double rhs) {
            readout_.quantity = quantity;
            readout_.unit = unit;
            readout_.value = value;
            readout_.energy_j = energy;
            readout_.equilibrium = std::abs(lhs - rhs) / std::max({std::abs(lhs), std::abs(rhs), 1e-30});
        };
        switch (preset_) {
        case Preset::heat_plate: {
            double power = p.at("power").value;
            double conductance = 400 * l * l / 0.001;
            double rise = power / conductance;
            result("surface temperature", "K", 300 + rise, power, power, rise * conductance);
            break;
        }
        case Preset::via_stress: {
            double strain = 17e-6 * p.at("delta_T").value;
            double stress = -110e9 * strain;
            double volume = std::numbers::pi * 25e-6 * 25e-6 * l;
            result("axial stress", "Pa", stress, -0.5 * stress * strain * volume, strain,
                   -stress / 110e9);
            break;
        }
        case Preset::cavity_resonance: {
            double v = p.at("voltage").value;
            constexpr double c = 299792458;
            double f = c / (std::numbers::sqrt2 * l);
            result("resonance", "Hz", f, 8.8541878128e-12 * v * v * l / 8, 4 * f * f / (c * c),
                   2 / (l * l));
            break;
        }
        case Preset::coil_proximity: {
            double i = p.at("current").value;
            double energy = 2e-7 * i * i * std::log(l / 1e-4);
            double force = 2e-7 * i * i / l;
            result("repulsive force", "N", force, energy, force * l, 2e-7 * i * i);
            break;
        }
        }
    }
    if (dirty.plots) {
        ++evaluations_[3];
        readout_.plot_value = readout_.value * p.at("scale").value;
    }
}
} // namespace kr::study
