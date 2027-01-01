// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/enclosure_code_mode.hpp"
#include <filesystem>

namespace kr {

// Use mm, N and MPa. The spring force at zero board deflection is k times travel.
struct FixtureOptions {
    double young_mpa = 20000, poisson = .15;
    double spring_n_mm = .8, travel_mm = 1.5, min_force_n = .65;
    double finger_radius_mm = 1, plate_mm = 5;
    int divisions = 16, max_fingers = 24, threads = 1;
    // Supply mesh nodes in fixture coordinates to check one fixed design.
    std::vector<Vec2> fixed_fingers;
};

struct FixtureContact {
    std::string reference, net;
    Vec2 mm;
    double deflection_mm = 0, force_n = 0;
    int header = 0, pin = 0;
};

struct FixtureLoad {
    std::vector<Vec2> fingers;
    std::vector<double> reactions_n;
    std::vector<FixtureContact> contacts;
    std::map<std::string, double> strain_ue;
    double peak_ue = 0, min_force_n = 0, initial_peak_ue = 0;
    bool flip_x = false;
};

struct FixtureDesign {
    FixtureLoad load;
    std::map<std::string, EnclosureSolid> plates;
    std::string carrier, proof;
};

// Throw on a failed check. The in-memory design still needs the KiCad check.
FixtureLoad solve_fixture(const KiCadPcb&, const FixtureOptions& = {});
FixtureDesign design_fixture(const KiCadPcb&, const FixtureOptions& = {});
void check_fixture_drc(std::string_view json);
void compile_fixture(const KiCadPcb&, const std::filesystem::path& output, const FixtureOptions& = {});

} // namespace kr
