// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/via_price_hull.hpp"

#include <algorithm>
#include <locale>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Nets = std::vector<std::vector<int>>;

Nets active_nets(const Board& board) {
    Nets nets;
    for (const auto& net : board.nets) {
        std::vector<int> pads;
        for (int id : net.pads) {
            if (board.pad_place(board.pads.at(id)) == PadPlace::OnBoard) pads.push_back(id);
        }
        if (pads.size() > 1) nets.push_back(std::move(pads));
    }
    return nets;
}

// The board fixes net and pad order. Replace each component ID by the first
// pad of that component on this net. Different DSU roots then give equal keys.
std::vector<int> partition(const Nets& nets, const std::vector<int>& groups) {
    std::vector<int> key;
    for (const auto& pads : nets) {
        std::map<int, int> first;
        for (int pad : pads) {
            const int component = groups[pad];
            if (component < 0) throw std::invalid_argument("Missing group for an on-board pad");
            key.push_back(first.emplace(component, pad).first->second);
        }
    }
    return key;
}

// A crossing in nm per via. Each difference fits in its original type because
// Item 280 admits only nonnegative lengths and via counts. Compare whole parts
// first. Each remainder product is less than INT_MAX squared, even on MSVC.
struct Crossing {
    std::int64_t nm = 0;
    int vias = 1;

    bool operator<(const Crossing& other) const {
        if (nm / vias != other.nm / other.vias) return nm / vias < other.nm / other.vias;
        return (nm % vias) * other.vias < (other.nm % other.vias) * vias;
    }

    ViaPrice price() const {
        const auto den = std::int64_t{1'000'000} * vias;
        const auto divisor = std::gcd(nm, den);
        return {nm / divisor, den / divisor};
    }
};

struct Vertex {
    std::size_t first_row;
    Crossing start;
    std::vector<int> attempts;
};

void calculate(ViaPriceGroup& group) {
    auto& rows = group.ranges;
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        const auto& x = a.choice;
        const auto& y = b.choice;
        if (x.via_count != y.via_count) return x.via_count > y.via_count;
        if (x.wirelength_nm != y.wirelength_nm) return x.wirelength_nm < y.wirelength_nm;
        return x.attempt_index < y.attempt_index;
    });

    // The slope of the minimum cost decreases as price increases. Remove the
    // previous vertex only for a strict inversion. Equality retains all routes
    // that win at a single price, including p = 0.
    std::vector<Vertex> hull;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& c = rows[i].choice;
        if (!hull.empty() && rows[hull.back().first_row].choice.via_count == c.via_count) {
            if (rows[hull.back().first_row].choice.wirelength_nm == c.wirelength_nm)
                hull.back().attempts.push_back(c.attempt_index);
            continue;
        }
        Crossing start;
        while (!hull.empty()) {
            const auto& prev = rows[hull.back().first_row].choice;
            Crossing cross{c.wirelength_nm - prev.wirelength_nm, prev.via_count - c.via_count};
            if (cross.nm >= 0 && !(cross < hull.back().start)) {
                start = cross;
                break;
            }
            hull.pop_back();
        }
        hull.push_back({i, start, {c.attempt_index}});
    }

    // Rows with the same slope and intercept share an interval. At a crossing
    // include the outgoing vertex and every vertex that starts there.
    for (std::size_t i = 0; i < hull.size(); ++i) {
        const auto& v = hull[i];
        const ViaPrice lo = v.start.price();
        std::optional<ViaPrice> hi;
        if (i + 1 < hull.size()) hi = hull[i + 1].start.price();
        for (std::size_t j = 0; j < v.attempts.size(); ++j) {
            auto& row = rows[v.first_row + j];
            row = {row.choice, true, lo, hi};
        }
        if (i && (i == 1 || hull[i - 1].start.price() != lo)) {
            ViaPriceTie tie{lo, lo, hull[i - 1].attempts};
            for (std::size_t j = i; j < hull.size() && hull[j].start.price() == lo; ++j) {
                const auto& ids = hull[j].attempts;
                tie.attempts.insert(tie.attempts.end(), ids.begin(), ids.end());
            }
            std::sort(tie.attempts.begin(), tie.attempts.end());
            group.ties.push_back(std::move(tie));
        }
        if (v.attempts.size() > 1 && hi != lo) group.ties.push_back({lo, hi, v.attempts});
    }
}

void write_price(std::ostream& out, ViaPrice price, bool json) {
    if (json) out << "{\"num\":" << price.num << ",\"den\":" << price.den << '}';
    else out << price.num << '/' << price.den;
}

void write_interval(std::ostream& out, ViaPrice lo, std::optional<ViaPrice> hi, bool json) {
    out << (json ? ",\"p_min\":" : "[");
    write_price(out, lo, json);
    out << (json ? ",\"p_max\":" : ", ");
    if (hi) write_price(out, *hi, json);
    else out << (json ? "null" : "+inf");
    if (!json) out << (hi ? "]" : ")");
}

std::string render(const ViaPriceReport& report, bool json) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::boolalpha << (json ? "{\"unit\":\"mm/via\",\"groups\":[" : "Via prices (mm/via)\n");
    for (std::size_t g = 0; g < report.groups.size(); ++g) {
        const auto& group = report.groups[g];
        if (json) out << (g ? "," : "") << "{\"ranges\":[";
        else out << "Group " << g + 1 << '\n';
        for (const auto& row : group.ranges) {
            const auto& c = row.choice;
            if (json) {
                if (&row != &group.ranges.front()) out << ',';
                out << "{\"attempt_index\":" << c.attempt_index << ",\"via_count\":" << c.via_count
                    << ",\"wirelength_nm\":" << c.wirelength_nm << ",\"is_default_selection\":"
                    << c.is_default_selection << ",\"has_optimal_price\":" << row.has_optimal_price;
            } else {
                out << "  Attempt " << c.attempt_index << (c.is_default_selection ? " (default) " : " ");
            }
            if (row.has_optimal_price) write_interval(out, row.p_min, row.p_max, json);
            else if (!json) out << "no optimal price";
            out << (json ? "}" : "\n");
        }
        if (json) out << "],\"ties\":[";
        for (const auto& tie : group.ties) {
            if (json) out << (&tie == &group.ties.front() ? "" : ",") << "{\"attempts\":[";
            else out << "  Tie ";
            for (std::size_t i = 0; i < tie.attempts.size(); ++i) out << (i ? "," : "") << tie.attempts[i];
            out << (json ? "]" : " ");
            write_interval(out, tie.p_min, tie.p_max, json);
            out << (json ? "}" : "\n");
        }
        if (json) out << "]}";
    }
    if (json) out << "]}";
    return out.str();
}

}  // namespace

ViaPriceReport via_price_hull(const Board& board, const PortfolioPareto& portfolio,
                              std::span<const ViaPriceVariant> variants) {
    const auto nets = active_nets(board);
    std::map<std::vector<int>, ViaPriceGroup> partitions;
    std::set<int> seen;
    const auto& automatic = portfolio.automatic();
    for (const auto& variant : variants) {
        // Use the Item 280 eligibility check and integer conversion once per
        // candidate. A combined frontier would discard ties and other partitions.
        const auto& candidate = variant.candidate;
        const PortfolioPareto single(std::span(&candidate, 1));
        if (!single.automatic()) continue;
        auto choice = *single.automatic();
        if (!seen.insert(choice.attempt_index).second) throw std::invalid_argument("Duplicate portfolio attempt index");
        if (variant.pad_groups.size() != board.pads.size())
            throw std::invalid_argument("Expected one group number per board pad");
        auto& group = partitions[partition(nets, variant.pad_groups)];
        choice.is_default_selection = automatic && automatic->attempt_index == choice.attempt_index;
        group.ranges.push_back({choice});
    }
    ViaPriceReport report;
    for (auto& [key, group] : partitions) {
        calculate(group);
        report.groups.push_back(std::move(group));
    }
    return report;
}

std::string ViaPriceReport::summary_json() const { return render(*this, true); }
std::string ViaPriceReport::summary_text() const { return render(*this, false); }

}  // namespace kr
