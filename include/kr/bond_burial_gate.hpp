// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace kr::burial {

enum class Fault { unspecified, void_, delamination, crack, open, short_ };
enum class Method { unspecified, optical, acoustic, xray, continuity };

struct Layer {
    std::string material;
    std::optional<int> thickness_um;
};

struct Access {
    // An empty, present stack means an exposed surface. Missing means unknown.
    std::optional<std::vector<Layer>> overburden;
    std::optional<int> aperture_um;
    std::set<std::string> reachable_pads;
};

struct Stage {
    std::string id;
    bool bond_after = false;
    std::map<std::string, Access> interfaces;
};

struct Envelope {
    int max_depth_um = -1, min_aperture_um = 0, min_feature_um = 0;
    std::optional<int> reference_snr_mdb, min_snr_mdb;
    // Measured upper loss bounds (millidecibels) through each thickness (um).
    // Use the next thicker bin. Never extrapolate or round loss down.
    std::map<std::string, std::map<int, int>> loss_mdb;
};

struct Calibration {
    Method method = Method::unspecified;
    Fault fault = Fault::unspecified;
    std::optional<Envelope> imaging;  // Required for each structural method.
};

struct Test {
    std::string calibration;
    bool scheduled = false;
    std::string pad;  // Physical contact for a continuity test.
};

struct Target {
    std::string id, interface_id;
    Fault fault = Fault::unspecified;
    std::size_t onset_stage = std::string::npos, through_stage = std::string::npos;  // Inclusive.
    int feature_um = 0;
    std::string pad;
    std::map<std::size_t, std::vector<Test>> opportunities;
};

struct Plan {
    std::vector<Stage> stages;
    std::map<std::string, Calibration> calibrations;
    std::vector<Target> targets;
};

struct Attempt {
    std::size_t stage = 0;
    std::string calibration, method, status;
    bool operator==(const Attempt&) const = default;
};

struct Finding {
    std::string target, interface_id;
    Fault fault = Fault::unspecified;
    std::size_t onset_stage = 0, through_stage = 0;
    std::optional<std::size_t> last_access, last_observation;
    std::vector<Attempt> attempts;
    bool operator==(const Finding&) const = default;
};

struct Coverage {
    std::size_t covered = 0, required = 0;
};

struct Bond {
    std::size_t stage = 0;
    std::string id;
    Coverage structural, electrical;
    std::vector<Finding> findings;
    bool blocked() const;
};

struct Report {
    std::vector<Bond> bonds;
    bool blocked() const;
    std::string json() const;
};

// Check a fixed schedule, not the quality of a manufactured part. Supply one
// target for each possible onset. Invalid orders and ambiguous IDs throw
// invalid_argument. Missing measurements deny credit in the returned report.
Report audit_bond_burial(const Plan& plan, std::size_t threads = 1);

}  // namespace kr::burial
