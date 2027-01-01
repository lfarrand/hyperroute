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
#include <istream>
#include <limits>
#include <memory>
#include <ostream>
#ifdef KR_MSRI_SQLITE
#include <sqlite3.h>
#endif
#include <set>
#include <stdexcept>
#include <tuple>

namespace kr::msri {
namespace {
using Row = detail::Row;
using Day = std::chrono::sys_days;
const Row legacy{"date",        "part",      "pinout_sha256", "supplier", "fab", "commodity",
                 "cost_micros", "available", "lead_days",     "nrnd",     "eol"};
const Row header = [] {
    Row fields = legacy;
    fields.insert(fields.end(), {"region", "ltb"});
    return fields;
}();
constexpr std::array labels{"supplier", "fab", "commodity", "region"};

void require(bool ok, const char *message) {
    if (!ok)
        throw std::invalid_argument(message);
}

int number(std::string_view s) {
    int n{};
    auto [end, err] = std::from_chars(s.data(), s.data() + s.size(), n);
    require(!s.starts_with('-') && err == std::errc{} && end == s.data() + s.size() && n >= 0,
            "expected nonnegative integer");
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

std::chrono::sys_seconds timestamp(std::string_view s) {
    using namespace std::chrono;
    auto day = date(s.substr(0, 10));
    if (s.size() == 10)
        return day;
    require(s.size() == 20 && s[10] == 'T' && s[13] == ':' && s[16] == ':' && s[19] == 'Z',
            "expected UTC timestamp");
    int h = number(s.substr(11, 2)), m = number(s.substr(14, 2)), sec = number(s.substr(17, 2));
    require(h < 24 && m < 60 && sec < 60, "invalid UTC time");
    return day + hours(h) + minutes(m) + seconds(sec);
}

std::vector<Row> sqlite_rows(std::string_view bytes) {
#ifdef KR_MSRI_SQLITE
    require(bytes.starts_with(std::string_view("SQLite format 3\0", 16)), "expected SQLite image");
    sqlite3 *raw = nullptr;
    int rc = sqlite3_open_v2(":memory:", &raw, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
    require(rc == SQLITE_OK, "cannot open memory database");
    // Keep a private buffer until the connection closes. Do not open a path or a URI.
    auto length = static_cast<sqlite3_int64>(bytes.size());
    auto *image = static_cast<unsigned char *>(sqlite3_malloc64(bytes.size()));
    require(image != nullptr, "cannot allocate SQLite image");
    std::copy(bytes.begin(), bytes.end(), image);
    require(sqlite3_deserialize(raw, "main", image, length, length,
                                SQLITE_DESERIALIZE_READONLY | SQLITE_DESERIALIZE_FREEONCLOSE) == SQLITE_OK,
            "invalid SQLite image");
    require(sqlite3_db_config(raw, SQLITE_DBCONFIG_TRUSTED_SCHEMA, 0, nullptr) == SQLITE_OK,
            "cannot restrict SQLite schema");
    // Views can use the system clock. Only accept an ordinary snapshot table.
    int tables = 0;
    auto found = [](void *count, int, char **, char **) {
        ++*static_cast<int *>(count);
        return 0;
    };
    require(sqlite3_exec(raw, "SELECT 1 FROM sqlite_master WHERE type='table' AND name='supply_snapshot'",
                         found, &tables, nullptr) == SQLITE_OK &&
                tables == 1,
            "missing supply_snapshot table");
    sqlite3_stmt *stmt = nullptr;
    rc = sqlite3_prepare_v3(raw, "SELECT * FROM main.supply_snapshot", -1, SQLITE_PREPARE_NO_VTAB, &stmt,
                            nullptr);
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> query(stmt, sqlite3_finalize);
    require(rc == SQLITE_OK, "cannot read supply_snapshot");
    std::vector<Row> result(1);
    int count = sqlite3_column_count(stmt);
    for (int i = 0; i < count; ++i)
        result.front().emplace_back(sqlite3_column_name(stmt, i));
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        auto &row = result.emplace_back();
        for (int i = 0; i < count; ++i) {
            int type = sqlite3_column_type(stmt, i);
            require(type == SQLITE_TEXT || type == SQLITE_INTEGER, "invalid SQLite value");
            auto *value = sqlite3_column_text(stmt, i);
            require(value != nullptr, "cannot read SQLite value");
            row.emplace_back(reinterpret_cast<const char *>(value), sqlite3_column_bytes(stmt, i));
        }
    }
    require(rc == SQLITE_DONE, "incomplete SQLite snapshot");
    return result;
#else
    (void)bytes;
    throw std::invalid_argument("SQLite support is disabled. Use CSV or JSON.");
#endif
}

std::vector<Row> rows(std::string_view bytes, Format format) {
    if (format != Format::json) {
        auto data = format == Format::csv ? detail::read_csv(bytes, "supply snapshot") : sqlite_rows(bytes);
        require(!data.empty() && (data.front() == header || data.front() == legacy), "bad supply header");
        for (const auto &row : data)
            require(row.size() == data.front().size(), "wrong supply row length");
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
        const auto &fields = root.arr_val.front().obj_val.size() == legacy.size() ? legacy : header;
        require(obj.obj_val.size() == fields.size(), "bad snapshot fields");
        auto &row = result.emplace_back();
        for (const auto &key : fields) {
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
    std::array<std::string, labels.size()> exposure;
    int cost, stock;
    std::string id;
    std::vector<int> samples;
    Day nrnd, ltb, eol;
    bool live(Day day) const { return stock > 0 && eol > day; }
};
using Pool = std::vector<const Source *>;
using Event = std::pair<size_t, std::string>;

Source parse(const Row &r) {
    bool extended = r.size() == header.size();
    auto present = [](const std::string &s) { return s.find_first_not_of(" \t\r\n") != s.npos; };
    for (size_t i = 1; i <= 5; ++i)
        require(present(r[i]), "missing source identity");
    require(!extended || present(r[11]), "missing region");
    require(r[2].size() == 64 && r[2].find_first_not_of("0123456789abcdef") == std::string::npos,
            "invalid pinout digest");
    std::vector<int> history;
    std::string_view samples = r[8];
    for (;;) {
        auto pos = samples.find('|');
        history.push_back(number(samples.substr(0, pos)));
        if (pos == samples.npos)
            break;
        samples.remove_prefix(pos + 1);
    }
    require(history.size() >= 2, "lead history too short");
    Day nrnd = r[9].empty() ? Day::max() : date(r[9]);
    Day eol = r[10].empty() ? Day::max() : date(r[10]);
    Day ltb = extended && !r[12].empty() ? date(r[12]) : Day::max();
    require((r[9].empty() || nrnd <= std::min(ltb, eol)) && (ltb == Day::max() || ltb <= eol),
            "invalid lifecycle sequence");
    return {r[2],         {r[3], r[4], r[5], extended ? r[11] : ""},
            number(r[6]), number(r[7]),
            r[1],         std::move(history),
            nrnd,         ltb,
            eol};
}

// Saturate at demand so excess stock cannot overflow the accumulator.
long long available(const Pool &pool, long long need, Day now, const Event *outage = nullptr) {
    long long units = 0;
    for (auto p : pool)
        if (p->eol > now && (!outage || p->exposure[outage->first] != outage->second))
            units = std::min(need, units + p->stock);
    return units;
}

// Use a weighted empirical distribution. A longer history must not give a
// source a larger share of the build.
using History = std::map<int, double>;
void statistics(const History &history, Risk &r) {
    double total = 0;
    for (auto [days, weight] : history) {
        total += weight;
        r.lead_mean_days += weight * days;
    }
    r.lead_mean_days /= total;
    double cumulative = 0;
    for (auto [days, weight] : history) {
        double delta = days - r.lead_mean_days;
        r.lead_variance_days2 += weight * delta * delta;
        if (cumulative + 1e-12 * total < .95 * total)
            r.lead_p95_days = days;
        cumulative += weight;
    }
    r.lead_variance_days2 /= total;
    r.lead_sigma_days = std::sqrt(r.lead_variance_days2);
}

struct Position {
    int quantity, price;
    Pool pool;
    Risk risk;
    History history;
};

void assess(Position &line, int boards, Day now, const std::vector<int> &horizons) {
    auto &r = line.risk;
    auto &pool = line.pool;
    std::sort(pool.begin(), pool.end(), [](auto a, auto b) { return a->id < b->id; });
    long long need = 1LL * boards * line.quantity;
    double n = static_cast<double>(pool.size()), lifecycle = 0;
    for (auto p : pool) {
        if (p->live(now))
            ++r.active_sources;
        std::map<int, size_t> counts;
        for (int days : p->samples)
            ++counts[days];
        for (auto [days, count] : counts)
            line.history[days] += count / (n * p->samples.size());
        lifecycle += (p->eol <= now                            ? 1.
                      : p->ltb <= now                          ? .8
                      : p->nrnd <= now                         ? .6
                      : p->eol <= now + std::chrono::days(365) ? .4
                                                               : 0.) /
                     n;
    }
    statistics(line.history, r);
    // Only stock that can supply this build gives credit for diversity.
    double hhi = 0;
    size_t dimensions = pool.front()->exposure.back().empty() ? 3 : 4;
    for (size_t i = 0; i < dimensions; ++i) {
        std::map<std::string, double> share;
        for (auto p : pool)
            if (p->live(now))
                share[p->exposure[i]] += 1. / r.active_sources;
        for (const auto &[_, s] : share)
            hhi += s * s / dimensions;
    }
    for (int d : horizons) {
        auto &point = r.curve.emplace_back(Horizon{d});
        auto day = now + std::chrono::days(d);
        for (auto p : pool) {
            if (p->eol <= day)
                point.eol_pct += 100 / n;
            else if (p->ltb <= day)
                point.ltb_pct += 100 / n;
            else if (p->nrnd <= day)
                point.nrnd_pct += 100 / n;
            else
                point.active_pct += 100 / n;
        }
    }
    r.shortage_pct = 100 * (1 - double(available(pool, need, now)) / need);
    double cv = r.lead_mean_days ? r.lead_sigma_days / r.lead_mean_days : 0;
    r.index =
        r.active_sources == 0 ? 100 : 50 * hhi + 20 * std::min(1., cv) + 20 * lifecycle + .1 * r.shortage_pct;
}

using Positions = std::map<std::string, Position>;
Assessment aggregate(const Positions &lines, int boards, Day now, double placements) {
    Assessment result;
    auto &bom = result.bom;
    History history;
    std::map<Event, Outage> losses;
    for (const auto &point : lines.begin()->second.risk.curve)
        bom.curve.push_back({point.days});
    for (const auto &[id, line] : lines) {
        double w = line.quantity;
        const Risk &r = line.risk;
        auto cost = 1LL * line.price * line.quantity;
        require(cost <= std::numeric_limits<long long>::max() - result.board_micros, "board cost overflow");
        result.board_micros += cost;
        bom.index += w * r.index;
        bom.active_sources += r.active_sources;
        bom.shortage_pct += w * r.shortage_pct;
        for (auto [days, weight] : line.history)
            history[days] += w * weight;
        for (size_t i = 0; i < bom.curve.size(); ++i) {
            bom.curve[i].active_pct += w * r.curve[i].active_pct;
            bom.curve[i].nrnd_pct += w * r.curve[i].nrnd_pct;
            bom.curve[i].ltb_pct += w * r.curve[i].ltb_pct;
            bom.curve[i].eol_pct += w * r.curve[i].eol_pct;
        }
        auto shortage = [&](const Event *event) {
            auto units = available(line.pool, 1LL * boards * line.quantity, now, event);
            return boards - static_cast<int>(units / line.quantity);
        };
        int initial = shortage(nullptr);
        if (initial) {
            result.baseline.short_lines.push_back(id);
            result.baseline.halted_boards = std::max(result.baseline.halted_boards, initial);
        }
        std::map<Event, int> affected;
        for (auto p : line.pool)
            for (size_t i = 0; i < labels.size(); ++i)
                if (!p->exposure[i].empty())
                    affected[{i, p->exposure[i]}] += p->live(now);
        for (const auto &[event, count] : affected) {
            auto &o = losses[event];
            if (count)
                o.exposed_placements_pct += 100 * w * count / r.active_sources;
            int lost = shortage(&event);
            if (lost && !initial)
                o.short_lines.push_back(id);
            o.halted_boards = std::max(o.halted_boards, lost);
        }
    }
    bom.index /= placements;
    bom.shortage_pct /= placements;
    for (auto &point : bom.curve) {
        point.active_pct /= placements;
        point.nrnd_pct /= placements;
        point.ltb_pct /= placements;
        point.eol_pct /= placements;
    }
    statistics(history, bom);
    auto percentages = [&](Outage &o) {
        o.exposed_placements_pct /= placements;
        o.build_pct = 100. * o.halted_boards / boards;
        o.lines_pct = 100. * o.short_lines.size() / lines.size();
    };
    percentages(result.baseline);
    for (auto &[event, o] : losses) {
        o.kind = labels[event.first];
        o.name = event.second;
        const auto &base = result.baseline;
        o.halted_boards = std::max(o.halted_boards, base.halted_boards);
        o.short_lines.insert(o.short_lines.end(), base.short_lines.begin(), base.short_lines.end());
        std::sort(o.short_lines.begin(), o.short_lines.end());
        percentages(o);
        result.outages.push_back(std::move(o));
    }
    return result;
}
} // namespace

Report simulate(std::string_view bytes, Format format, std::string_view as_of, int max_age, int boards,
                const std::vector<Line> &lines) {
    using namespace std::chrono;
    auto now = floor<days>(timestamp(as_of));
    std::vector<int> horizons{0, 90};
    for (int y : {1, 2, 3, 5}) {
        auto target = year_month_day(now) + years(y);
        sys_days anniversary =
            target.ok() ? sys_days(target) : sys_days(target.year() / target.month() / last);
        horizons.push_back(static_cast<int>((anniversary - now).count()));
    }
    return simulate(bytes, format, as_of, max_age, boards, lines, horizons);
}

Report simulate(std::string_view bytes, Format format, std::string_view as_of, int max_snapshot_age_days,
                int boards, const std::vector<Line> &lines, const std::vector<int> &horizons) {
    using namespace std::chrono;
    require(boards > 0 && !lines.empty() && !horizons.empty() && horizons.front() >= 0 &&
                std::is_sorted(horizons.begin(), horizons.end()) && max_snapshot_age_days >= 0,
            "invalid build, age or horizon");
    Report result;
    auto reference = timestamp(as_of);
    Day now = floor<days>(reference);
    std::map<std::string, Source> parts;
    for (const auto &r : rows(bytes, format)) {
        auto age = reference - timestamp(r[0]);
        require(age >= seconds::zero() && age <= days(max_snapshot_age_days),
                "stale or future supply snapshot");
        require(parts.empty() || r[0] == result.snapshot_timestamp, "mixed snapshot dates");
        result.snapshot_timestamp = r[0];
        result.age_days = static_cast<int>(floor<days>(age).count());
        result.age_seconds = age.count();
        require(parts.emplace(r[1], parse(r)).second, "duplicate part");
    }
    Positions positions;
    std::set<std::string> allocated;
    double placements = 0;
    for (const auto &l : lines) {
        require(l.per_board > 0 && parts.contains(l.primary), "unknown part or bad quantity");
        const auto &main = parts.at(l.primary);
        bool primary_only = l.in_use.empty() && l.approved.empty();
        require((primary_only && l.verified_pinout_sha256.empty()) || l.verified_pinout_sha256 == main.digest,
                "missing or incorrect design pinout digest");
        placements += l.per_board;
        auto ids = l.in_use;
        ids.push_back(l.primary);
        Position line{l.per_board, main.cost, {}, {}, {}};
        for (const auto &id : ids) {
            require(allocated.insert(id).second && parts.contains(id), "reused or missing inventory");
            const auto &p = parts.at(id);
            require(p.digest == main.digest, "pinout mismatch");
            line.pool.push_back(&p);
        }
        assess(line, boards, now, horizons);
        result.parts.emplace(l.primary, line.risk);
        positions.emplace(l.primary, std::move(line));
    }
    static_cast<Assessment &>(result) = aggregate(positions, boards, now, placements);
    for (const auto &l : lines) {
        const auto &main = parts.at(l.primary);
        for (const auto &id : std::set<std::string>(l.approved.begin(), l.approved.end())) {
            auto key = std::make_pair(l.primary, id);
            if (!parts.contains(id) || allocated.contains(id))
                result.refused[key] = "missing or committed";
            else if (const auto &p = parts.at(id); p.digest != main.digest)
                result.refused[key] = "pinout mismatch";
            else if (!p.live(now))
                result.refused[key] = "unavailable";
            else {
                auto &current = positions.at(l.primary);
                Position trial{l.per_board, p.cost, current.pool, {}, {}};
                trial.pool.push_back(&p);
                assess(trial, boards, now, horizons);
                if (trial.risk.index >= current.risk.index) {
                    result.refused[key] = "no improvement";
                    continue;
                }
                // Use the new primary key. This gives the same order as a replay.
                auto original = positions.extract(l.primary);
                positions.emplace(id, std::move(trial));
                auto after = aggregate(positions, boards, now, placements);
                positions.erase(id);
                positions.insert(std::move(original));
                double gain = result.bom.index - after.bom.index;
                long long delta = p.cost - main.cost;
                double ratio = delta <= 0 ? std::numeric_limits<double>::infinity() : gain * 1e6 / delta;
                result.ranking.push_back(
                    {l.primary, id, delta, after.bom.index, ratio, main.cost, p.cost, std::move(after)});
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

void explore(std::string_view snapshot, Format format, std::string_view as_of, int max_age, int boards,
             std::string_view bom_csv, std::istream &choices, std::ostream &out) {
    const Row fields{"primary", "per_board", "verified_pinout_sha256", "in_use", "approved"};
    auto data = detail::read_csv(bom_csv, "design BOM");
    require(!data.empty() && data.front() == fields, "bad BOM header");
    auto list = [](const std::string &cell) {
        std::vector<std::string> ids;
        for (size_t start = 0; start < cell.size();) {
            auto end = cell.find('|', start);
            ids.push_back(cell.substr(start, end - start));
            if (end == cell.npos)
                break;
            start = end + 1;
        }
        return ids;
    };
    std::vector<Line> original;
    for (size_t i = 1; i < data.size(); ++i) {
        const auto &r = data[i];
        require(r.size() == fields.size() && !r[2].empty(), "incomplete design BOM");
        original.push_back({r[0], number(r[1]), list(r[3]), list(r[4]), r[2]});
    }
    auto lines = original;
    for (;;) {
        auto report = simulate(snapshot, format, as_of, max_age, boards, lines);
        out << "Snapshot " << report.snapshot_timestamp << " age (s) " << report.age_seconds << '\n';
        auto show = [&](const std::string &name, const Risk &r) {
            out << name << " MSRI " << r.index << " sources " << r.active_sources
                << " lead days (mean, sigma, P95) " << r.lead_mean_days << ' ' << r.lead_sigma_days << ' '
                << r.lead_p95_days << "\nDays Active% NRND% LTB% EOL%\n";
            for (const auto &h : r.curve)
                out << h.days << ' ' << h.active_pct << ' ' << h.nrnd_pct << ' ' << h.ltb_pct << ' '
                    << h.eol_pct << '\n';
        };
        for (const auto &[id, risk] : report.parts)
            show(id, risk);
        show("BOM", report.bom);
        out << "Board cost (micros) " << report.board_micros << "\nLoss Lines% Build% Placements%\n";
        auto loss = [&](const Outage &o) {
            out << o.lines_pct << ' ' << o.build_pct << ' ' << o.exposed_placements_pct << '\n';
        };
        out << "Baseline ";
        loss(report.baseline);
        for (const auto &o : report.outages) {
            out << o.kind << ' ' << o.name << ' ';
            loss(o);
        }
        for (const auto &[key, reason] : report.refused)
            out << "Refused " << key.first << " -> " << key.second << " (" << reason << ")\n";
        size_t rank = 0;
        for (const auto &s : report.ranking)
            out << ++rank << " " << s.primary << " -> " << s.alternate << " MSRI " << s.new_bom_index
                << " P95 " << s.after.bom.lead_p95_days << " unit micros " << s.unit_before_micros << " -> "
                << s.unit_after_micros << " board micros " << s.after.board_micros
                << " MSRI reduction per currency unit " << s.reduction_per_currency << '\n';
        out << "Select a source. Enter 0 to reset or q to exit.\n" << std::flush;
        std::string choice;
        if (!std::getline(choices, choice) || choice == "q")
            return;
        size_t index = number(choice);
        require(index <= rank, "invalid source number");
        if (!index) {
            lines = original;
            continue;
        }
        const auto &selected = report.ranking[index - 1];
        for (auto &line : lines)
            if (line.primary == selected.primary) {
                line.in_use.push_back(line.primary);
                line.primary = selected.alternate;
                std::erase(line.approved, selected.alternate);
            }
    }
}
} // namespace kr::msri
