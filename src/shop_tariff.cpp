// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/shop_preview.hpp"

#include "ai_cost_cliff_native.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <limits>

namespace kr::cost_cliff {
namespace {
using enum Measure;
constexpr std::int64_t max_cents = (1LL << 53) - 1;

Citation cite(const ShopTariff& tariff) {
    std::string bytes;
    auto field = [&](const std::string& s) { bytes += std::to_string(s.size()) + ":" + s; };
    field(tariff.shop);
    field(tariff.timestamp_utc);
    field(tariff.finish);
    field(std::to_string(tariff.quantity));
    for (const auto& [key, scale] : tariff.scales) {
        field(std::to_string(static_cast<int>(key)));
        field(std::to_string(scale.maximum));
        field(std::to_string(scale.fees.size()));
        for (const auto& fee : scale.fees) {
            field(fee.line);
            field(std::to_string(fee.above));
            field(std::to_string(fee.cents));
        }
    }
    return {tariff.timestamp_utc, input_sha256(bytes)};
}

struct Reading {
    std::uint64_t total = 0;
    std::vector<std::string> ids;
    std::vector<std::uint64_t> cumulative;

    bool add(const std::string& id, std::uint64_t amount = 1) {
        if (!amount || amount > std::numeric_limits<std::uint64_t>::max() - total) return false;
        total += amount;
        ids.push_back(id);
        cumulative.push_back(total);
        return true;
    }
};

std::optional<ShopPrice> price(const ShopTariff& tariff, const ShopFeatures& board) {
    if (board.finish != tariff.finish || board.copper_layers.empty()) return {};
    std::map<Measure, Reading> readings;
    std::set<std::string> ids;
    auto unique = [&](const auto& id) { return !id.empty() && ids.insert(id).second; };
    std::set<std::pair<unsigned, bool>> slots;
    for (const auto& slot : board.slots) {
        if (!unique(slot.id) || !slot.width_um) return {};
        if (slots.emplace(slot.width_um, slot.plated).second) readings[SlotClasses].add(slot.id);
    }
    for (const auto& area : board.areas)
        if (!unique(area.id) || !readings[FinishUm2].add(area.id, area.area_um2)) return {};
    std::set<unsigned> tools;
    for (const auto& hit : board.drills) {
        if (!unique(hit.id) || !hit.diameter_um) return {};
        readings[DrillHits].add(hit.id);
        if (tools.insert(hit.diameter_um).second) readings[DrillTools].add(hit.id);
    }
    for (const auto& layer : board.copper_layers) {
        if (!unique(layer)) return {};
        readings[CopperLayers].add(layer);
    }

    ShopPrice out;
    std::set<std::string> lines;
    for (auto key : {SlotClasses, FinishUm2, DrillHits, DrillTools, CopperLayers}) {
        const auto it = tariff.scales.find(key);
        if (it == tariff.scales.end()) return {};
        const auto& scale = it->second;
        const auto& reading = readings[key];
        if (reading.total > scale.maximum) return {};
        for (const auto& fee : scale.fees) {
            if (fee.line.empty() || !lines.insert(fee.line).second || fee.above >= scale.maximum ||
                fee.cents <= 0) return {};
            if (reading.total <= fee.above) continue;
            const auto& sums = reading.cumulative;
            const auto crossing = std::upper_bound(sums.begin(), sums.end(), fee.above);
            const auto index = static_cast<std::size_t>(crossing - sums.begin());
            out.lines.push_back({key, fee, reading.total, reading.ids[index], reading.ids});
            if (out.surcharges.cents > max_cents - fee.cents) return {};
            out.surcharges.cents += fee.cents;
        }
    }
    return out;
}
} // namespace

ShopReview assess_shop(const Config& cfg, const std::optional<ShopTariff>& tariff, const ShopFeatures& board,
                       const std::vector<QuotedFee>& quote, const std::optional<ShopFeatures>& trial) {
    if (!tariff || tariff->shop.empty() || tariff->finish.empty() || !cfg.order_quantity ||
        tariff->quantity != cfg.order_quantity || tariff->scales.size() != 5) return {};
    const auto issued = detail::timestamp(tariff->timestamp_utc);
    const auto reference = detail::timestamp(cfg.reference_timestamp_utc);
    if (!issued || !reference || *issued > *reference) return {};

    ShopReview result;
    result.before = price(*tariff, board);
    if (!result.before || result.before->lines.size() != quote.size()) return {};
    std::map<std::string, int> expected;
    for (const auto& line : result.before->lines) expected.emplace(line.fee.line, line.fee.cents);
    for (const auto& item : quote) {
        auto line = expected.find(item.line);
        if (line == expected.end() || line->second != item.cents) return {};
        expected.erase(line);
    }
    result.status = Status::Assessed;
    if (trial) {
        auto updated = price(*tariff, *trial);
        if (updated && updated->surcharges.cents < result.before->surcharges.cents) {
            result.savings_cents = result.before->surcharges.cents - updated->surcharges.cents;
            result.after = std::move(updated);
        }
    }
    return result;
}

// In shop mode the old profile can suggest an edit. Only the reconciled
// shop tariff can price fabrication. Keep the BOM charge on a supply edit.
void detail::reprice(Report& report, const pareto::Board& base, const Config& cfg) {
    const auto& request = *cfg.shop;
    const auto features = request.measure ? request.measure(base) : std::nullopt;
    auto review = features ? assess_shop(cfg, request.tariff, *features, request.quote) : ShopReview{};
    report.fab = review.status;
    if (!review.before) {
        report.fab_source.reset();
        report.ranked.clear();
        return;
    }
    const auto& tariff = *request.tariff;
    report.fab_source = cite(tariff);
    report.shop_price = std::make_shared<ShopPrice>(std::move(*review.before));
    const auto original = report.shop_price->surcharges.cents;
    std::vector<Cliff> verified;
    for (auto& c : report.ranked) {
        if (!c.remediation || !c.after) continue;
        const auto trial = request.measure(c.remediation->after);
        const auto updated = trial ? price(tariff, *trial) : std::nullopt;
        if (!updated) continue;
        if (c.tier != Tier::Supply) {
            c.before = {};
            c.after = Quote{};
            c.setup_fee_delta_usd = 0;
            c.lead_time_days_delta = 0;
        }
        if (c.before.cents > max_cents - original ||
            c.after->cents > max_cents - updated->surcharges.cents) continue;
        c.before.cents += original;
        c.after->cents += updated->surcharges.cents;
        c.savings_cents = c.before.cents - c.after->cents;
        if (c.savings_cents <= 0) continue;
        c.dollar_delta_usd = c.savings_cents / 100.0;
        verified.push_back(std::move(c));
    }
    report.ranked = std::move(verified);
}
} // namespace kr::cost_cliff
