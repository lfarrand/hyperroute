// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/assembly_stock.hpp"

#include <algorithm>
#include <iomanip>
#include <locale>
#include <sstream>
#include <tuple>
#include <utility>

namespace kr {
namespace {

using Quantity = std::int64_t;
using Index = std::size_t;
using OfferKey = std::pair<std::string, std::string>;
using DemandKey = std::tuple<std::string, std::string, std::string>;

bool valid(const std::string& text) {
    return !text.empty() && text != "~" && text.front() != ' ' && text.back() != ' ' &&
           std::none_of(text.begin(), text.end(), [](unsigned char c) { return c < 32 || c == 127; });
}

bool valid(const VariantCostPart& part) {
    return valid(part.manufacturer) && valid(part.order_code) && valid(part.package);
}

bool valid(const AssemblyPinMap& pins) {
    return !pins.empty() && std::all_of(pins.begin(), pins.end(), [](const auto& pin) {
        return valid(pin.first) && valid(pin.second);
    });
}

AssemblyStockReport refused(std::string reason, AssemblyStockStatus status = AssemblyStockStatus::Invalid) {
    return {status, std::move(reason), {}, {}};
}

// A purchase can supply any number of units up to the last full pack.
// There is no capacity if that pack count cannot meet the minimum order.
Quantity capacity(const VariantCostOffer& offer) {
    const auto full = offer.stock - offer.stock % offer.pack_size;
    return full >= offer.minimum_order ? full : 0;
}

struct Edge {
    Index to, reverse;
    Quantity remaining;
};

// Add one reference at a time. A reverse edge can move an earlier assignment
// to another approved offer. Each path increases the total fitted quantity
// without reducing the number of units already fitted to any reference.
class Allocation {
public:
    Allocation(Index nodes, Index budget) : graph_(nodes), parent_(nodes), budget_(budget) {}

    bool step() {
        if (!budget_) return false;
        --budget_;
        return true;
    }

    void connect(Index from, Index to, Quantity amount) {
        graph_[from].push_back({to, graph_[to].size(), amount});
        graph_[to].push_back({from, graph_[from].size() - 1, 0});
    }

    bool fill(Index start, Index sink, Quantity& shortage) {
        while (shortage > 0) {
            // Reset only the nodes visited in the previous search.
            for (const auto node : queue_) parent_[node] = nullptr;
            queue_.clear();
            queue_.push_back(start);
            for (Index i = 0; i < queue_.size() && !parent_[sink]; ++i) {
                const auto node = queue_[i];
                for (auto& edge : graph_[node]) {
                    if (!step()) return false;
                    if (!edge.remaining || edge.to == start || parent_[edge.to]) continue;
                    parent_[edge.to] = &graph_[edge.to][edge.reverse];
                    queue_.push_back(edge.to);
                    if (edge.to == sink) break;
                }
            }
            if (!parent_[sink]) break;
            auto amount = shortage;
            for (auto node = sink; node != start; node = parent_[node]->to) {
                const auto& back = *parent_[node];
                amount = std::min(amount, graph_[back.to][back.reverse].remaining);
            }
            for (auto node = sink; node != start; node = parent_[node]->to) {
                auto& back = *parent_[node];
                graph_[back.to][back.reverse].remaining -= amount;
                back.remaining += amount;
            }
            shortage -= amount;
        }
        return true;
    }

    const std::vector<Edge>& edges(Index node) const { return graph_[node]; }

private:
    std::vector<std::vector<Edge>> graph_;
    std::vector<Edge*> parent_;  // The graph is fixed before the first search.
    std::vector<Index> queue_;
    Index budget_;
};

}  // namespace

AssemblyStockReport allocate_assembly_stock(const AssemblyOrder& order) {
    if (!order.oldest_quote.ok() || !order.as_of.ok() || order.oldest_quote > order.as_of)
        return refused("Invalid quote date range");
    if (order.batches.empty()) return refused("Missing assembly batches");

    std::map<DemandKey, std::pair<AssemblyDemand, const AssemblyApproval*>> rows;
    std::set<std::pair<std::string, std::string>> batches;
    for (const auto& batch : order.batches) {
        const auto& variant = batch.assembly.variant;
        if (!valid(batch.board) || batch.boards <= 0 || (!variant.empty() && !valid(variant)))
            return refused("Invalid board, variant or board count");
        if (!batches.emplace(batch.board, variant).second) return refused("Duplicate assembly batch");
        for (const auto& part : batch.assembly.parts) {
            if (part.dnp) continue;
            VariantCostPart fitted{part.manufacturer, part.mpn, part.package};
            if (!valid(part.reference) || !valid(fitted)) return refused("Invalid fitted part");
            const auto it = batch.by_reference.find(part.reference);
            if (it == batch.by_reference.end() || !valid(it->second.pins))
                return refused("Missing or invalid pin map for a fitted part");
            for (const auto& alt : it->second.alternates)
                if (!valid(alt) || alt.package != part.package) return refused("Invalid alternate or package");
            AssemblyDemand row{batch.board, variant, part.reference, fitted, batch.boards, batch.boards, {}};
            const DemandKey key{batch.board, variant, part.reference};
            if (!rows.try_emplace(key, std::move(row), &it->second).second)
                return refused("Duplicate fitted reference");
        }
    }

    std::map<OfferKey, const AssemblyStockOffer*> offers;
    for (const auto& entry : order.offers) {
        const auto& offer = entry.offer;
        if (!offer.public_stock) continue;
        if (!valid(offer.channel) || !valid(offer.offer_id) || !offer.stock_date.ok())
            return refused("Invalid public offer ID, channel or date");
        if (offer.stock_date < order.oldest_quote || offer.stock_date > order.as_of) continue;
        if (!valid(offer.part) || !valid(entry.pins) || offer.stock < 0 ||
            offer.minimum_order < 1 || offer.pack_size < 1)
            return refused("Invalid part, pin map or stock terms");
        if (!offers.emplace(OfferKey{offer.channel, offer.offer_id}, &entry).second)
            return refused("Duplicate public offer in one channel");
    }

    AssemblyStockReport report;
    report.status = AssemblyStockStatus::Complete;
    const auto sink = rows.size() + offers.size();
    Allocation flow(sink + 1, order.search_limit);
    std::map<VariantCostPart, std::vector<std::pair<Index, const AssemblyPinMap*>>> by_part;
    auto node = rows.size();
    for (const auto& [key, entry] : offers) {
        const auto available = capacity(entry->offer);
        if (available) {
            flow.connect(node, sink, available);
            by_part[entry->offer.part].emplace_back(node, &entry->pins);
        }
        ++node;
    }

    constexpr auto exhausted = "Stock search limit reached";
    for (auto& [key, data] : rows) {
        auto& [row, approval] = data;
        const auto connect = [&](const VariantCostPart& part) {
            const auto it = by_part.find(part);
            if (it == by_part.end()) return true;
            for (const auto& [offer, pins] : it->second) {
                if (!flow.step()) return false;
                if (*pins == approval->pins) flow.connect(report.demand.size(), offer, row.required);
            }
            return true;
        };
        if (!connect(row.fitted)) return refused(exhausted, AssemblyStockStatus::Unknown);
        for (const auto& alt : approval->alternates)
            if (alt != row.fitted && !connect(alt)) return refused(exhausted, AssemblyStockStatus::Unknown);
        report.demand.push_back(std::move(row));
    }

    for (Index i = 0; i < report.demand.size(); ++i) {
        auto& shortage = report.demand[i].shortage;
        if (!flow.fill(i, sink, shortage)) return refused(exhausted, AssemblyStockStatus::Unknown);
        if (shortage) report.status = AssemblyStockStatus::Shortage;
    }

    node = rows.size();
    for (const auto& [key, entry] : offers) {
        const auto& offer = entry->offer;
        const auto& edges = flow.edges(node++);
        if (edges.empty()) continue;
        const auto allocated = capacity(offer) - edges.front().remaining;
        if (!allocated) continue;
        for (const auto& edge : edges) {
            if (edge.to != sink && edge.remaining)
                report.demand[edge.to].assigned.emplace(report.purchases.size(), edge.remaining);
        }
        // Both terms are at most capacity, which is a multiple of pack_size.
        const auto units = std::max(allocated, offer.minimum_order);
        const auto ordered = (1 + (units - 1) / offer.pack_size) * offer.pack_size;
        report.purchases.push_back({offer.channel, offer.offer_id, offer.part, offer.stock_date,
                                    offer.stock, allocated, ordered});
    }
    return report;
}

std::string format_assembly_stock_json(const AssemblyStockReport& report) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    const char* status = "invalid";
    switch (report.status) {
        case AssemblyStockStatus::Complete: status = "complete"; break;
        case AssemblyStockStatus::Shortage: status = "shortage"; break;
        case AssemblyStockStatus::Invalid: break;
        case AssemblyStockStatus::Unknown: status = "unknown"; break;
    }
    // The allocator rejects control characters in all identifiers.
    const auto part = [&](const VariantCostPart& p) {
        out << "{\"manufacturer\":" << std::quoted(p.manufacturer)
            << ",\"mpn\":" << std::quoted(p.order_code) << ",\"package\":" << std::quoted(p.package) << '}';
    };
    out << "{\"status\":" << std::quoted(status) << ",\"reason\":" << std::quoted(report.reason)
        << ",\"demand\":[";
    bool first = true;
    for (const auto& row : report.demand) {
        if (!first) out << ',';
        first = false;
        out << "{\"board\":" << std::quoted(row.board) << ",\"variant\":" << std::quoted(row.variant)
            << ",\"reference\":" << std::quoted(row.reference) << ",\"fitted\":";
        part(row.fitted);
        out << ",\"required\":" << row.required << ",\"shortage\":" << row.shortage << ",\"assigned\":[";
        bool start = true;
        for (const auto& [index, units] : row.assigned) {
            if (!start) out << ',';
            start = false;
            out << "{\"purchase\":" << index << ",\"units\":" << units << '}';
        }
        out << "]}";
    }
    out << "],\"purchases\":[";
    first = true;
    for (const auto& purchase : report.purchases) {
        if (!first) out << ',';
        first = false;
        const auto date = purchase.stock_date;
        out << "{\"channel\":" << std::quoted(purchase.channel) << ",\"offer_id\":"
            << std::quoted(purchase.offer_id) << ",\"part\":";
        part(purchase.part);
        out << ",\"stock_date\":[" << int(date.year()) << ',' << unsigned(date.month()) << ','
            << unsigned(date.day()) << "],\"stock\":" << purchase.stock
            << ",\"allocated\":" << purchase.allocated << ",\"ordered\":" << purchase.ordered << '}';
    }
    out << "]}";
    return out.str();
}

}  // namespace kr
