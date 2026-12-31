// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/dfa_solder_audit.hpp"

#include <compare>
#include <string_view>

namespace kr::dfa {

enum class Contact { SideToSide, SideToEnd, EndToEnd, PinToBody };
enum class Tier { Low, Standard, Tall };
Tier height_tier(double height_um);

struct PackageClass {
    std::string name;
    Tier tier = Tier::Low;
    auto operator<=>(const PackageClass&) const = default;
};

// Minimum edge distances in micrometres, indexed in Contact order.
// Keys are unordered pairs. Missing combinations fail closed.
class FourWayMatrix {
  public:
    using Limits = std::array<int, 4>;
    void set(PackageClass a, PackageClass b, Limits limits);
    const Limits& get(PackageClass a, PackageClass b) const;
    std::string csv() const;
    std::string json() const;
    static FourWayMatrix from_csv(std::string_view text);
    static FourWayMatrix from_json(std::string_view text);

  private:
    std::map<std::pair<PackageClass, PackageClass>, Limits> rows_;
};

// Board frame, um and degrees. Local +X is the package length axis.
// Edge indices are -Y, +X, +Y, -X. Mark the physical terminal edges
// on the supplied envelope (including protruding leads).
struct Package {
    std::string id, type;
    Vec2 center, size;
    double rotation_deg = 0, height_um = 0;
    std::array<bool, 4> pins{};
    Face face = Face::Front;
};

enum class Signal { Clear, Amber, Red };
struct Approach {
    std::string first, second;
    Contact contact;
    int edge_a, edge_b;
    Vec2 a, b; // closest points, segment a-b for the overlay
    double gap_um, minimum_um;
    Signal signal;
    // Analytic capsule around the approached edge, including both round caps.
    Shape limit_ring, warning_ring;
    // Minkowski offsets of the two oriented envelopes. The complete halo
    // is the union of the body and its four edge capsules at either radius.
    std::array<Vec2, 4> outline_a, outline_b;
    std::array<Shape, 4> halo(bool first_body, bool warning) const;
};

// The closest physical edges select the rule. A parallel face contact wins
// over an incident corner. Results use stable ID order, including during drag.
std::vector<Approach> batch_dfa(const FourWayMatrix&, const std::vector<Package>&, double amber_um = 50);
std::vector<Approach> drag_halos(const FourWayMatrix&, const Package& moving,
                                 const std::vector<Package>& scene, double amber_um = 50);

} // namespace kr::dfa
