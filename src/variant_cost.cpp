// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/variant_cost.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace kr {
namespace {

constexpr auto limit = std::numeric_limits<std::int64_t>::max();

bool missing(const std::string& text) {
    return text.find_first_not_of(" \t\r\n\v\f") == std::string::npos || text == "~";
}

bool valid_currency(const std::string& code) {
    return code.size() == 3 && std::all_of(code.begin(), code.end(), [](char c) {
        return c >= 'A' && c <= 'Z';
    });
}

struct OfferIndex {
    std::map<VariantCostPart, const VariantCostOffer*> by_part;
    std::map<std::string, std::size_t> uses;
    std::map<std::string, const FeederOffer*> feeders;
    const AssemblyCatalog* catalog = nullptr;
};

std::string price_line(VariantCostLine& line, const VariantCostRequest& request, const OfferIndex& offers) {
    if (std::cmp_greater(line.references.size(), limit / request.boards)) return "Required quantity overflow";
    line.required = static_cast<std::int64_t>(line.references.size()) * request.boards;
    const auto& part = line.part;
    if (missing(part.manufacturer) || missing(part.order_code) || missing(part.package))
        return "Missing manufacturer, order code or package";
    const auto match = offers.by_part.find(part);
    if (match == offers.by_part.end()) return "No public offer for this part and channel";
    if (!match->second) return "More than one public offer for this part and channel";
    const auto& offer = *match->second;
    line.offer_id = offer.offer_id;
    line.currency = offer.currency;
    line.stock_date = offer.stock_date;
    if (missing(offer.offer_id)) return "Missing offer ID";
    if (offers.uses.at(offer.offer_id) != 1) return "Duplicate offer ID";
    if (!valid_currency(offer.currency)) return "Missing or invalid offer currency";
    if (offer.currency != request.currency) return "Offer currency differs from the requested currency";
    if (!offer.stock_date.ok()) return "Missing or invalid stock date";
    if (offer.stock_date < request.oldest_quote) return "Stale quote";
    if (offer.stock_date > request.as_of) return "Future quote";
    if (offer.minimum_order < 1 || offer.pack_size < 1) return "Invalid minimum order or pack size";

    if (const auto* catalog = offers.catalog) {
        if (offer.stock_date != catalog->date) return "Quote date differs from snapshot";
        const auto& feeder = *offers.feeders.at(offer.offer_id);
        line.tier = feeder.tier;
        line.form = feeder.form;
        if (line.tier == FeederTier::Extended) line.feeder_micros = catalog->extended_fee_micros;
        else if (line.tier != FeederTier::Basic) return "Unknown feeder tier";
        if (line.form == SupplyForm::CutTape) line.attrition = catalog->cut_tape_loss;
        else if (line.form == SupplyForm::Reel) line.attrition = catalog->reel_loss;
        else return "Unknown supply form";
        if (line.attrition > limit - line.required) return "Attrition overflow";
    }
    const auto quantity = std::max(line.required + line.attrition, offer.minimum_order);
    const auto packs = 1 + (quantity - 1) / offer.pack_size;
    if (packs > limit / offer.pack_size) return "Order quantity overflow";
    line.ordered = packs * offer.pack_size;
    line.excess = line.ordered - line.required;
    if (line.ordered > offer.stock) return "Insufficient public stock";

    std::set<std::int64_t> thresholds;
    const VariantCostBreak* selected = nullptr;
    for (const auto& tier : offer.breaks) {
        if (tier.from_quantity < 1 || !thresholds.insert(tier.from_quantity).second)
            return "Invalid or duplicate price break";
        if (tier.from_quantity <= line.ordered && (!selected || tier.from_quantity > selected->from_quantity))
            selected = &tier;
    }
    if (!selected) return "No applicable price break";
    line.price_break = *selected;
    if (!selected->unit_price_micros) return "Missing unit price";
    const auto price = *selected->unit_price_micros;
    if (price < 0) return "Negative unit price";
    if (price > limit / line.ordered) return "Subtotal overflow";
    const auto material = price * line.ordered;
    if (material > limit - line.feeder_micros) return "Feeder fee overflow";
    line.subtotal_micros = material + line.feeder_micros;
    return {};
}

VariantCostReport calculate(const AssemblyVariantReport& assembly, const VariantCostRequest& request,
                            const std::vector<VariantCostOffer>& offers, const AssemblyCatalog* catalog) {
    VariantCostReport report;
    report.variant = assembly.variant;
    report.request = request;
    if (catalog) report.snapshot_date = catalog->date;
    if (request.boards < 1) report.refusal = "Invalid board count";
    else if (missing(request.channel)) report.refusal = "Missing sales channel";
    else if (!valid_currency(request.currency)) report.refusal = "Missing or invalid requested currency";
    else if (!request.oldest_quote.ok() || !request.as_of.ok() || request.oldest_quote > request.as_of)
        report.refusal = "Invalid quote date range";
    if (!report.refusal.empty()) return report;

    OfferIndex index;
    index.catalog = catalog;
    const auto add = [&](const VariantCostOffer& offer) {
        if (!offer.public_stock || offer.channel != request.channel) return;
        ++index.uses[offer.offer_id];
        auto [it, inserted] = index.by_part.emplace(offer.part, &offer);
        if (!inserted) it->second = nullptr;  // Do not pool stock or select by input order.
    };
    for (const auto& offer : offers) add(offer);
    if (catalog) {
        if (!catalog->date.ok() || catalog->date > request.as_of) {
            report.refusal = "Unknown or future catalog date";
        } else if (catalog->date < request.oldest_quote) {
            report.snapshot_status = SnapshotStatus::Stale;
            report.refusal = "Stale catalog";
        } else if (catalog->channel != request.channel || catalog->currency != request.currency) {
            report.refusal = "Catalog channel or currency mismatch";
        } else if (std::min({catalog->cut_tape_loss, catalog->reel_loss, catalog->extended_fee_micros,
                             catalog->top_setup_micros, catalog->bottom_setup_micros}) < 0) {
            report.refusal = "Missing catalog fees or attrition";
        }
        if (!report.refusal.empty()) return report;
        for (const auto& entry : catalog->parts) {
            add(entry.offer);
            if (entry.offer.public_stock && entry.offer.channel == request.channel)
                index.feeders.emplace(entry.offer.offer_id, &entry);
        }
    }
    std::map<VariantCostPart, std::vector<std::string>> groups;
    for (const auto& part : assembly.parts) {
        if (part.dnp) continue;
        if (catalog) {
            if (part.layer == "F.Cu") report.top_setup_micros = catalog->top_setup_micros;
            else if (part.layer == "B.Cu") report.bottom_setup_micros = catalog->bottom_setup_micros;
            else report.refusal = "Unknown assembly side";
        }
        groups[{part.manufacturer, part.mpn, part.package}].push_back(part.reference);
    }

    if (!report.refusal.empty()) return report;
    if (report.top_setup_micros > limit - report.bottom_setup_micros) {
        report.refusal = "Setup fee overflow";
        return report;
    }
    std::int64_t total = report.top_setup_micros + report.bottom_setup_micros;
    for (auto& [part, references] : groups) {
        auto& line = report.lines.emplace_back();
        line.part = part;
        line.references = std::move(references);
        line.refusal = price_line(line, request, index);
        if (!line.subtotal_micros) report.refusal = "Incomplete part costs";
        else if (*line.subtotal_micros > limit - total) report.refusal = "Total overflow";
        else total += *line.subtotal_micros;
    }
    if (report.refusal.empty()) {
        report.total_micros = total;
        if (catalog) report.snapshot_status = SnapshotStatus::Current;
    }
    return report;
}

}  // namespace

VariantCostReport calculate_variant_cost(const AssemblyVariantReport& assembly,
                                         const VariantCostRequest& request,
                                         const std::vector<VariantCostOffer>& offers) {
    return calculate(assembly, request, offers, nullptr);
}

VariantCostReport calculate_assembly_cost(const AssemblyVariantReport& assembly,
                                          const VariantCostRequest& request,
                                          const AssemblyCatalog& catalog) {
    return calculate(assembly, request, {}, &catalog);
}

}  // namespace kr
