// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_pareto_explorer.hpp"
#include "kr/fab_profile_audit.hpp"
#include "kr/verification_scorecard.hpp"

#include <memory>

namespace kr { struct GhostDesign; struct GhostProject; }

namespace kr::cost_cliff {

enum class Status { Unassessed, Assessed };
enum class Tier { SecondSide, FinePitch, HDI, NonstandardDrill, ExtraTools,
                  GoldFinish, Layers, Area, Panel, Supply };
enum class Lifecycle { Active, NRND, Obsolete };
enum class Library { Basic, Extended };

// Flat, additive *order* surcharges, each charged once. Missing tariff
// entries mean that the corresponding tier is outside this profile.
struct Charge {
    int cents = 0, setup_cents = 0, days = 0;
};
struct FabProfile {
    std::string snapshot_timestamp_utc;
    FabCapabilityProfile standard;
    std::map<Tier, Charge> tariffs;
    std::set<double> standard_drills_mm;
    unsigned included_tools = 0, included_layers = 0;
    double included_area_mm2 = 0, panel_width_mm = 0, panel_height_mm = 0;
    unsigned included_panels = 0; // rectangular, zero kerf, best uniform orientation
};

struct CatalogPart {
    std::string package, pinout, function_value; // exact local qualification keys
    Lifecycle lifecycle_status = Lifecycle::Active;
    Library basic_vs_extended = Library::Basic;
    double volts = 0, amps = 0, watts = 0, max_temp_c = 0; // Derated limits.
    // An explicit zero is different from an absent local quote or inventory.
    std::optional<int> unit_price_cents, setup_cents, lead_days;
    std::optional<std::uint64_t> stock_qty;
    std::set<std::string> pin_compatible_alternates;
    std::optional<double> unit_price_usd() const {
        if (!unit_price_cents) return {};
        return *unit_price_cents / 100.0;
    }
};
struct Snapshot {
    std::string snapshot_timestamp_utc; // YYYY-MM-DDTHH:MM:SSZ
    std::map<std::string, CatalogPart> part_catalog;
};
struct Limits {
    double volts = 0, amps = 0, watts = 0, max_temp_c = 0;
};
struct ShopRequest;
struct ShopPrice;
struct Config {
    std::optional<FabProfile> fab;
    std::optional<Snapshot> supply;
    std::string reference_timestamp_utc;
    unsigned stale_days = 30, order_quantity = 1;
    pareto::Engines engines;
    Limits limits{}; // Required for native review. Use derated limits.
    std::set<std::string> movable_passives{}; // Approved footprint references.
    std::shared_ptr<const ShopRequest> shop{}; // Use the exact quote in shop_preview.hpp.
};
struct Offender {
    std::string id, refdes, net, layer;
    double x_mm, y_mm;
    std::string metric;
    double measured, threshold;
};
struct Quote {
    std::int64_t cents = 0, setup_cents = 0; // Total includes setup.
    int days = 0;
    std::set<Tier> tiers;
};
struct Citation {
    std::string timestamp_utc, sha256;
};
struct Cliff {
    Tier tier;
    std::vector<Offender> objects;
    // Positive savings for the order, including setup. For a diagnostic
    // without a fix this is the isolated tier premium, not a promised saving.
    double dollar_delta_usd = 0, setup_fee_delta_usd = 0;
    int lead_time_days_delta = 0;
    std::string mpn, alternate;
    bool priced = false;
    std::int64_t savings_cents = 0;
    // All fab surcharges or the affected BOM line for this order.
    Quote before;
    std::optional<Quote> after;
    std::optional<VerificationDelta> verification;
    std::optional<pareto::Preview> remediation;
};
struct Report {
    Status fab = Status::Unassessed, supply = Status::Unassessed;
    std::optional<Citation> fab_source, supply_source;
    std::vector<std::string> warnings;
    std::vector<Cliff> ranked;
    std::shared_ptr<const ShopPrice> shop_price{};
};
// Use projections without native PCB bytes only for analysis.
Report assess(const pareto::Board&, const Config&);
// Read the base assembly. Only return edits that pass Item 815 on a copy.
Report assess_native(const GhostDesign&, const GhostProject&);

} // namespace kr::cost_cliff
