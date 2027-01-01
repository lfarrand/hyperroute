// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/ai_cost_cliff_optimizer.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/smt_feeder_planner.hpp"

namespace kr::cost_cliff {

// Supply stable feature IDs in manufacturing order. Use disjoint finish areas.
struct Slot {
    std::string id;
    unsigned width_um = 0;
    bool plated = false;
};
struct DrillHit {
    std::string id;
    unsigned diameter_um = 0;
};
struct FinishArea {
    std::string id;
    std::uint64_t area_um2 = 0;
};
struct ShopFeatures {
    std::string finish;
    std::vector<Slot> slots;
    std::vector<FinishArea> areas;
    std::vector<DrillHit> drills;
    std::vector<std::string> copper_layers;
};

enum class Measure { SlotClasses, FinishUm2, DrillHits, DrillTools, CopperLayers };
struct Fee {
    std::string line;
    std::uint64_t above = 0; // Exclusive. Add this fee once for the order.
    int cents = 0;
};
struct Scale {
    std::uint64_t maximum = 0; // Inclusive limit of the supplied prices.
    std::vector<Fee> fees;
};
struct ShopTariff {
    std::string shop, timestamp_utc, finish;
    unsigned quantity = 0;
    std::map<Measure, Scale> scales;
};
struct QuotedFee {
    std::string line;
    int cents = 0;
};
struct ShopRequest {
    std::optional<ShopTariff> tariff;
    std::vector<QuotedFee> quote;
    // Read the complete feature list again for each proposed revision.
    std::function<std::optional<ShopFeatures>(const pareto::Board&)> measure;
};
struct LocatedFee {
    Measure measure;
    Fee fee;
    std::uint64_t measured;
    std::string crossing_id;
    std::vector<std::string> contributors;
};
struct ShopPrice {
    Quote surcharges;
    std::vector<LocatedFee> lines;
};
struct ShopReview {
    Status status = Status::Unassessed;
    std::optional<ShopPrice> before, after;
    std::optional<std::int64_t> savings_cents;
};
// Compare all surcharge lines. Return a trial price only for a net saving.
ShopReview assess_shop(const Config&, const std::optional<ShopTariff>&, const ShopFeatures&,
                       const std::vector<QuotedFee>&, const std::optional<ShopFeatures>& trial = {});

enum class Material { Copper, Mask, Silk };
struct Region {
    Material material = Material::Copper;
    std::string layer, legend;
    std::vector<exact::Point> ring_nm;
    bool hole = false;
};
using PanelUnit = std::vector<Region>;
struct DesignCount {
    std::size_t distinct = 0;
    std::vector<std::size_t> indices; // In order of first use.
};
std::optional<DesignCount> panel_designs(const std::vector<PanelUnit>&);

struct TapeStrip {
    std::string id;
    SmtLine line;
    std::size_t pockets = 0, leader = 0, reload_loss = 0;
    std::set<std::size_t> damaged{}, splices{};
    int pick_quarters = 0;
    std::set<int> allowed_turns{0};
    double pitch_mm = 4;
};
struct BasicSwap {
    std::string reference, from, to;
};
struct SwapChecks {
    bool electrical = false, mechanical = false;
};
// The host must check the complete proposed assembly against the original.
using CheckSwaps = std::function<SwapChecks(const SmtJob&, const SmtJob&)>;
struct FeedRequest {
    SmtJob panel;
    std::vector<TapeStrip> strips;
    unsigned reload_every = 1; // Zero prohibits a reload in the order.
    std::vector<BasicSwap> approved{};
    CheckSwaps check{};
};
struct Pick {
    std::string strip, bank, mpn, reference;
    int slot;
    std::size_t pocket, panel, placement;
    int turn_quarters;
    bool operator==(const Pick&) const = default;
};
struct FeedReview {
    Status status = Status::Unassessed;
    std::optional<SmtProgram> program;
    std::vector<Pick> schedule;
    std::optional<Pick> exhausted;
};
// The order quantity counts identical panels. All indices start at zero.
FeedReview prove_feed(const Config&, const FeedRequest&);

} // namespace kr::cost_cliff
