// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/supply_chain_risk_msri.hpp"

#include "assembly_csv.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <tuple>

namespace kr::msri {
namespace {
using Row = detail::Row;
using Day = std::chrono::sys_days;
const Row header{"date",        "part",      "pinout_sha256", "supplier", "fab", "commodity",
                 "cost_micros", "available", "lead_days",     "nrnd",     "eol"};
constexpr std::array labels{"supplier", "fab", "commodity"};

void require(bool ok, const char *message) {
    if (!ok)
        throw std::invalid_argument(message);
}

int number(std::string_view s) {
    int n{};
    auto [end, err] = std::from_chars(s.data(), s.data() + s.size(), n);
    require(err == std::errc{} && end == s.data() + s.size() && n >= 0, "expected nonnegative integer");
    return n;
}

Day date(std::string_view text) {
    using namespace std::chrono;
    require(text.size() == 10 && text[4] == '-' && text[7] == '-' &&
                text.find_first_not_of("0123456789-") == text.npos,
            "invalid date");
    require(text.substr(0, 4).find('-') == text.npos && text.substr(5, 2).find('-') == text.npos &&
                text.substr(8).find('-') == text.npos,
            "invalid date digits");
    auto d = year(number(text.substr(0, 4))) / number(text.substr(5, 2)) / number(text.substr(8));
    require(d.ok() && int(d.year()) > 0, "invalid calendar date");
    return d;
}

std::vector<Row> rows(std::string_view bytes, Format format) {
    if (format == Format::csv) {
        auto data = detail::read_csv(bytes, "supply snapshot");
        require(!data.empty() && data.front() == header, "bad supply header");
        data.erase(data.begin());
        return data;
    }
    using Kind = detail::JsonValue::Kind;
    detail::JsonValue root;
    std::string error;
    require(detail::StrictJsonParser(bytes).parse(root, error) && root.kind == Kind::Array,
            "expected supply array");
    std::vector<Row> result;
    for (const auto &obj : root.arr_val) {
        require(obj.obj_val.size() == header.size(), "bad snapshot fields");
        auto &row = result.emplace_back();
        for (const auto &key : header) {
            require(obj.obj_val.contains(key), "missing snapshot field");
            const auto &v = obj.obj_val.at(key);
            bool numeric = key == "cost_micros" || key == "available";
            require(numeric ? v.is_int : v.kind == Kind::String, "bad snapshot field type");
            row.push_back(numeric ? std::to_string(v.int_val) : v.str_val);
        }
    }
    return result;
}

struct Source {
    std::string digest;
    std::array<std::string, 3> exposure;
    int cost, stock;
    double sigma, cv;
    Day nrnd, eol;
};
using Pool = std::vector<const Source *>;
using Event = std::pair<size_t, std::string>;

Source parse(const Row &r) {
    for (size_t i = 1; i <= 5; ++i)
        require(r[i].find_first_not_of(" \t\r\n") != std::string::npos, "missing source identity");
    require(r[2].size() == 64 && r[2].find_first_not_of("0123456789abcdef") == std::string::npos,
            "invalid pinout digest");
    double mean = 0, m2 = 0, n = 0;
    std::string_view samples = r[8];
    for (;;) {
        auto pos = samples.find('|');
        double value = number(samples.substr(0, pos)), delta = value - mean;
        mean += delta / ++n;
        m2 += delta * (value - mean);
        if (pos == samples.npos)
            break;
        samples.remove_prefix(pos + 1);
    }
    require(n >= 2, "lead history too short");
    double sigma = std::sqrt(m2 / n);
    Day nrnd = r[9].empty() ? Day::max() : date(r[9]);
    Day eol = r[10].empty() ? Day::max() : date(r[10]);
    require(r[9].empty() || nrnd <= eol, "NRND after EOL");
    return {r[2], {r[3], r[4], r[5]}, number(r[6]), number(r[7]), sigma, mean ? sigma / mean : 0, nrnd, eol};
}

// Saturate at demand so excess stock cannot overflow the accumulator.
long long available(const Pool &pool, long long need, Day now, const Event *outage = nullptr) {
    long long units = 0;
    for (auto p : pool)
        if (p->eol > now && (!outage || p->exposure[outage->first] != outage->second))
            units = std::min(need, units + p->stock);
    return units;
}

Risk assess(const Pool &pool, long long need, Day now, const std::vector<int> &horizons) {
    Risk r;
    double n = static_cast<double>(pool.size()), hhi = 0, lifecycle = 0, variability = 0;
    for (size_t i = 0; i < labels.size(); ++i) {
        std::map<std::string, double> share;
        for (auto p : pool)
            share[p->exposure[i]] += 1 / n;
        for (const auto &[_, s] : share)
            hhi += s * s / labels.size();
    }
    for (auto p : pool) {
        r.lead_sigma_days += p->sigma / n;
        variability += std::min(1., p->cv) / n;
        lifecycle += (p->eol <= now                            ? 1.
                      : p->nrnd <= now                         ? .6
                      : p->eol <= now + std::chrono::days(365) ? .4
                                                               : 0.) /
                     n;
    }
    for (int d : horizons) {
        auto &point = r.curve.emplace_back(Horizon{d});
        auto day = now + std::chrono::days(d);
        for (auto p : pool) {
            if (p->eol <= day)
                point.eol_pct += 100 / n;
            else if (p->nrnd <= day)
                point.nrnd_pct += 100 / n;
        }
    }
    r.index =
        50 * hhi + 20 * variability + 20 * lifecycle + 10 * (1 - double(available(pool, need, now)) / need);
    return r;
}
} // namespace

Report simulate(std::string_view bytes, Format format, std::string_view as_of, int max_snapshot_age_days,
                int boards, const std::vector<Line> &lines, const std::vector<int> &horizons) {
    require(boards > 0 && !lines.empty() && !horizons.empty() && horizons.front() >= 0 &&
                std::is_sorted(horizons.begin(), horizons.end()),
            "invalid build or horizon");
    Report result;
    Day now = date(as_of);
    std::map<std::string, Source> parts;
    for (const auto &r : rows(bytes, format)) {
        require(r.size() == header.size(), "wrong supply row length");
        auto age = (now - date(r[0])).count();
        require(age >= 0 && age <= max_snapshot_age_days, "stale or future supply snapshot");
        require(parts.empty() || age == result.age_days, "mixed snapshot dates");
        result.age_days = static_cast<int>(age);
        require(parts.emplace(r[1], parse(r)).second, "duplicate part");
    }
    std::map<std::string, Pool> pools;
    std::set<std::string> allocated;
    std::set<Event> events;
    double placements = 0;
    for (const auto &l : lines) {
        require(l.per_board > 0 && parts.contains(l.primary), "unknown part or bad quantity");
        placements += l.per_board;
        auto ids = l.in_use;
        ids.push_back(l.primary);
        std::sort(ids.begin(), ids.end());
        for (const auto &id : ids) {
            require(allocated.insert(id).second && parts.contains(id), "reused or missing inventory");
            const auto &p = parts.at(id);
            require(p.digest == parts.at(l.primary).digest, "pinout mismatch");
            pools[l.primary].push_back(&p);
            for (size_t i = 0; i < labels.size(); ++i)
                events.emplace(i, p.exposure[i]);
        }
    }
    auto &bom = result.bom;
    for (int d : horizons)
        bom.curve.push_back({d});
    for (const auto &l : lines) {
        auto risk = assess(pools.at(l.primary), 1LL * boards * l.per_board, now, horizons);
        double w = l.per_board / placements;
        bom.index += w * risk.index;
        bom.lead_sigma_days += w * risk.lead_sigma_days;
        for (size_t i = 0; i < horizons.size(); ++i) {
            bom.curve[i].nrnd_pct += w * risk.curve[i].nrnd_pct;
            bom.curve[i].eol_pct += w * risk.curve[i].eol_pct;
        }
        result.parts.emplace(l.primary, std::move(risk));
    }
    auto outage = [&](const Event *event) {
        Outage o;
        if (event) {
            o.kind = labels[event->first];
            o.name = event->second;
        }
        for (const auto &l : lines) {
            const auto &pool = pools.at(l.primary);
            if (event) {
                auto affected = std::count_if(pool.begin(), pool.end(), [&](const auto *p) {
                    return p->exposure[event->first] == event->second;
                });
                o.exposed_placements_pct += 100. * l.per_board / placements * affected / pool.size();
            }
            auto units = available(pool, 1LL * boards * l.per_board, now, event);
            int shortage = boards - static_cast<int>(units / l.per_board);
            if (shortage)
                o.short_lines.push_back(l.primary);
            o.halted_boards = std::max(o.halted_boards, shortage);
        }
        o.build_pct = 100. * o.halted_boards / boards;
        o.lines_pct = 100. * o.short_lines.size() / lines.size();
        return o;
    };
    result.baseline = outage(nullptr);
    for (const auto &e : events)
        result.outages.push_back(outage(&e));
    for (const auto &l : lines) {
        const auto &main = parts.at(l.primary);
        for (const auto &id : std::set<std::string>(l.approved.begin(), l.approved.end())) {
            auto key = std::make_pair(l.primary, id);
            if (!parts.contains(id) || allocated.contains(id))
                result.refused[key] = "missing or committed";
            else if (const auto &p = parts.at(id); p.digest != main.digest)
                result.refused[key] = "pinout mismatch";
            else if (p.stock == 0 || p.eol <= now)
                result.refused[key] = "unavailable";
            else {
                auto trial = pools.at(l.primary);
                trial.push_back(&p);
                auto risk = assess(trial, 1LL * boards * l.per_board, now, horizons);
                double gain = (result.parts.at(l.primary).index - risk.index) * l.per_board / placements;
                long long delta = p.cost - main.cost;
                if (gain <= 0)
                    result.refused[key] = "no improvement";
                else
                    result.ranking.push_back(
                        {l.primary, id, delta, bom.index - gain,
                         delta <= 0 ? std::numeric_limits<double>::infinity() : gain * 1e6 / delta});
            }
        }
    }
    std::sort(result.ranking.begin(), result.ranking.end(), [](const Scenario &a, const Scenario &b) {
        if (a.reduction_per_currency != b.reduction_per_currency)
            return a.reduction_per_currency > b.reduction_per_currency;
        return std::tie(a.new_bom_index, a.delta_micros, a.primary, a.alternate) <
               std::tie(b.new_bom_index, b.delta_micros, b.primary, b.alternate);
    });
    return result;
}
} // namespace kr::msri
