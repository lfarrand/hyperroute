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

    const auto quantity = std::max(line.required, offer.minimum_order);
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
    line.subtotal_micros = price * line.ordered;
    return {};
}

}  // namespace

VariantCostReport calculate_variant_cost(const AssemblyVariantReport& assembly,
                                         const VariantCostRequest& request,
                                         const std::vector<VariantCostOffer>& offers) {
    VariantCostReport report;
    report.variant = assembly.variant;
    report.request = request;
    if (request.boards < 1) report.refusal = "Invalid board count";
    else if (missing(request.channel)) report.refusal = "Missing sales channel";
    else if (!valid_currency(request.currency)) report.refusal = "Missing or invalid requested currency";
    else if (!request.oldest_quote.ok() || !request.as_of.ok() || request.oldest_quote > request.as_of)
        report.refusal = "Invalid quote date range";
    if (!report.refusal.empty()) return report;

    OfferIndex index;
    for (const auto& offer : offers) {
        if (!offer.public_stock || offer.channel != request.channel) continue;
        ++index.uses[offer.offer_id];
        auto [it, inserted] = index.by_part.emplace(offer.part, &offer);
        if (!inserted) it->second = nullptr;  // Do not pool stock or select by input order.
    }
    std::map<VariantCostPart, std::vector<std::string>> groups;
    for (const auto& part : assembly.parts) {
        if (!part.dnp) groups[{part.manufacturer, part.mpn, part.package}].push_back(part.reference);
    }

    std::int64_t total = 0;
    for (auto& [part, references] : groups) {
        auto& line = report.lines.emplace_back();
        line.part = part;
        line.references = std::move(references);
        line.refusal = price_line(line, request, index);
        if (!line.subtotal_micros) report.refusal = "Incomplete part costs";
        else if (*line.subtotal_micros > limit - total) report.refusal = "Total overflow";
        else total += *line.subtotal_micros;
    }
    if (report.refusal.empty()) report.total_micros = total;
    return report;
}

}  // namespace kr
