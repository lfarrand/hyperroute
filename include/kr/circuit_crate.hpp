// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/eco_reqif_governance.hpp"

namespace kr::cosynth {
struct Power;
struct Files;
}

namespace kr::crate {

using Strings = std::map<std::string, std::string>;
struct Supply {
    std::string rail;
    int low_mv{}, high_mv{}, continuous_ma{}, peak_ma{};
};
struct Load {
    std::string rail, path;
    int low_mv{}, high_mv{}, steady_ma{}, extra_inrush_ma{}, slew_ma_per_us{}, bounce_uv{};
};
// A driver guarantees setup and hold before skew. A receiver requires
// setup and hold after skew. Capacitance is capacity or demand respectively.
struct Pad {
    std::string bus, ref, pin;
    bool driver{};
    int low_mv{}, high_mv{}, setup_ps{}, hold_ps{}, skew_ps{}, capacitance_ff{}, fanout{};
};
struct Thermal {
    int ambient_mk{}, edge_mk{}, power_mw{}, self_mk_per_w{}, junction_mk{}, coupled_mk{};
};
struct Boundary {
    int near_uv_m{}, far_uv_m{}, near_limit_uv_m{}, far_limit_uv_m{}, keepaway_um{}, shield_db{};
};
struct Fabrication {
    int low_um{}, high_um{}, layers{}, trace_um{}, space_um{}, drill_um{}, width_um{}, depth_um{}, height_um{};
};
struct Module {
    std::string name, version;
    Strings dependencies;
    std::vector<Supply> supplies;
    std::vector<Load> loads;
    std::vector<Pad> pads;
    Thermal thermal{};
    Boundary em{};
    Fabrication fab{};
    Strings files; // Flat names and raw bytes. No extraction.
};

struct Return {
    int resistance_mohm{}, inductance_nh{};
};
struct Site {
    int width_um{}, depth_um{}, height_um{}, keepaway_um{}, shield_db{};
};
struct Board {
    std::map<std::string, Return> returns;
    std::map<std::string, Site> sites;
    int ambient_mk{}, edge_mk{}, coupling_mk_per_w{};
    int thickness_um{}, layers{}, trace_um{}, space_um{}, drill_um{};
    // Optional native checks for a complete project revision.
    const cosynth::Power* power = nullptr;
    const cosynth::Files* firmware = nullptr;
};

struct Catalog {
    Strings trusted_keys; // Module name to independent Ed25519 public key.
    std::vector<std::string> archives;
    Strings roots; // Required names and SemVer constraints.
};

// All entry points reject malformed or unauthenticated inputs with exceptions.
// No path, key store, network, clock or resolver state outside these arguments.
std::string pack(const Module&, const EcoSeed&);
Module unpack(std::string_view archive, const Strings& trusted_keys);
std::string resolve(const Catalog&, unsigned threads = 1);
bool verify_lock(const Catalog&, std::string_view lock);

struct Bound {
    std::string domain, assumption, consumer, providers, resource;
    std::int64_t actual, limit; // actual <= limit
    std::int64_t margin() const { return limit - actual; }
    bool operator==(const Bound&) const = default;
};
struct Proof {
    std::string lock;
    std::vector<Bound> bounds;
    bool passed() const;
    bool operator==(const Proof&) const = default;
};

// Reauthenticate the lock before any layout work. A negative margin is
// a counterexample at the indicated simultaneous endpoint.
Proof prove(const Catalog&, std::string_view lock, const Board&, unsigned threads = 1);
bool replay(const Catalog&, const Board&, const Proof&);

} // namespace kr::crate
