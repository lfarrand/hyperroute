// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_wca_opt.hpp"

#include "kr/external_spice_adapter.hpp"
#include "kr/portable_from_chars.hpp"
#include "kr/spice_execution_sandbox.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string_view>

#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace kr::wca {
namespace {
namespace fs = std::filesystem;

void check(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}

std::string lower(std::string text) {
    for (auto& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}

struct Workspace {
    fs::path path;
    Workspace() {
        // Only the private directory name varies between runs.
        std::random_device entropy;
        path = fs::temp_directory_path() /
               ("kr-wca-" + std::to_string(entropy()) + "-" + std::to_string(entropy()));
#ifdef _WIN32
        const bool made = fs::create_directory(path);
#else
        const bool made = ::mkdir(path.c_str(), 0700) == 0;
#endif
        check(made, "Cannot create the SPICE directory");
    }
    ~Workspace() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string analysis_card(const ModelBench& b) {
    // Only the runner can supply analysis cards. Require a device that
    // uses the model. Check its references after substitution.
    bool device = false;
    std::istringstream lines(b.cards);
    for (std::string line; std::getline(lines, line);) {
        const auto first = line.find_first_not_of(" \t");
        if (first == line.npos || line[first] == '*') continue;
        check(line[first] != '.', "Use element cards only in the model bench");
        device |= std::string_view("dDmMxX").find(line[first]) != line.npos;
    }
    check(device && !b.output.empty(), "Specify a device and an output node");
    check(b.source.empty() == b.positive_node.empty() &&
              (b.source.empty() || b.analysis == Analysis::operating_point),
          "Specify both DC supply fields");
    if (b.analysis == Analysis::operating_point) return ".op";
    check(b.points >= 2 && b.points <= 200000 && b.stop > b.start && std::isfinite(b.stop),
          "Invalid model sweep grid");
    std::ostringstream card;
    card.imbue(std::locale::classic());
    card << std::setprecision(17);
    if (b.analysis == Analysis::ac) {
        check(b.start > 0, "Use positive frequencies");
        card << ".ac lin " << b.points << ' ' << b.start << ' ' << b.stop;
    } else {
        check(b.analysis == Analysis::transient && b.start == 0 && b.stop / (b.points - 1) > 0,
              "Invalid transient interval");
        card << ".tran " << b.stop / (b.points - 1) << ' ' << b.stop;
    }
    return card.str();
}

double parse_double(std::string_view token) {
    double value{};
    const auto* end = token.data() + token.size();
    const auto [ptr, error] = kr::from_chars_portable(token.data(), end, value);
    check(error == std::errc{} && ptr == end && std::isfinite(value), "Invalid ngspice sample");
    return value;
}

Metrics simulate(const ModelBench& bench, const std::string& card, std::string_view cards, ModelTrace& trace) {
    lint_spice_model(cards);
    auto deck = spice_sandbox::sanitize(std::string(cards) + "\n" + card + "\n.end\n", {});
    // A comment works as the title even when the adapter checks the deck again.
    deck.replace(0, deck.find('\n'), "* Model sweep");
    Workspace dir;
    std::ofstream file(dir.path / "deck", std::ios::binary);
    file << deck;
    file.close();
    check(file.good(), "Cannot write the model bench");
    const bool ran = kr::detail::run_isolated_ngspice(dir.path);
    std::ifstream log(dir.path / "log");
    check(ran && log.good(), "ngspice failed to run the model bench");
    for (std::string line; std::getline(log, line);) {
        const auto text = lower(line);
        for (const auto* problem : {"error", "warning", "failed", "aborted", "singular matrix", "ignored"})
            check(text.find(problem) == text.npos, line);
    }
    check(log.eof() && !log.bad(), "Cannot read the ngspice log");
    std::ifstream raw(dir.path / "raw", std::ios::binary);
    return detail::read_ngspice_plot(raw, bench, trace);
}
} // namespace

namespace detail {
// ngspice stores binary64 rows under Binary: or text rows under Values:.
// AC has two values per column. The imaginary part of frequency is unspecified.
Metrics read_ngspice_plot(std::istream& raw, const ModelBench& b, ModelTrace& trace) {
    const bool ac = b.analysis == Analysis::ac;
    const bool op = b.analysis == Analysis::operating_point;
    const std::string plot = op ? "Operating Point" : ac ? "AC Analysis" : "Transient Analysis";
    std::size_t columns = 0, rows = 0;
    bool format = false, mode = false;
    auto line = [&] {
        std::string text;
        check(bool(std::getline(raw, text)), "Incomplete ngspice header");
        if (text.ends_with('\r')) text.pop_back();
        return text;
    };
    for (auto field = line(); field != "Variables:"; field = line()) {
        if (field.starts_with("Plotname: ")) mode = field.substr(10) == plot;
        if (field.starts_with("Flags: ")) format = field.substr(7) == (ac ? "complex" : "real");
        if (field.starts_with("No. Variables:")) columns = std::stoul(field.substr(14));
        if (field.starts_with("No. Points:")) rows = std::stoul(field.substr(11));
    }
    check(mode && format && columns && rows && rows <= 1000000 && columns <= 8000000 / rows,
          "Invalid ngspice plot");
    std::map<std::string, std::size_t> index;
    for (std::size_t i = 0; i < columns; ++i) {
        std::istringstream fields(line());
        std::size_t number{};
        std::string name;
        check((fields >> number >> name) && number == i && index.emplace(lower(name), i).second,
              "Invalid ngspice columns");
        if (!i && !op) check(name == (ac ? "frequency" : "time"), "Incorrect ngspice axis");
    }
    const auto data_tag = line();
    const bool binary = data_tag == "Binary:";
    const bool ascii = data_tag == "Values:";
    check((binary || ascii) && (op ? rows == 1 : !ac || rows == b.points), "Incomplete model sweep");
    auto column = [&](const std::string& name) {
        check(index.contains(lower(name)), "Missing probe " + name);
        return index.at(lower(name)) * (ac ? 2 : 1);
    };
    const auto out = column("v(" + b.output + ")");
    std::vector<double> row(columns * (ac ? 2 : 1));
    if (binary) {
        for (std::size_t i = 0; i < rows; ++i) {
            check(bool(raw.read(reinterpret_cast<char*>(row.data()),
                                static_cast<std::streamsize>(row.size() * sizeof(double)))),
                  "Incomplete ngspice samples");
            trace.axis.push_back(op ? 0 : row.front());
            trace.samples.emplace_back(row[out], ac ? row[out + 1] : 0);
        }
        check(raw.peek() == std::char_traits<char>::eof(), "Unexpected extra ngspice data");
    } else {
        raw.imbue(std::locale::classic());
        for (std::size_t i = 0; i < rows; ++i) {
            std::size_t row_index{};
            check((raw >> row_index) && row_index == i, "Incomplete ngspice samples");
            for (std::size_t j = 0; j < columns; ++j) {
                std::string token;
                check(bool(raw >> token), "Incomplete ngspice samples");
                const auto comma = token.find(',');
                if (ac) {
                    check(comma != token.npos, "Invalid ngspice sample");
                    row[2 * j] = parse_double(std::string_view(token).substr(0, comma));
                    row[2 * j + 1] = parse_double(std::string_view(token).substr(comma + 1));
                } else {
                    check(comma == token.npos, "Invalid ngspice sample");
                    row[j] = parse_double(token);
                }
            }
            trace.axis.push_back(op ? 0 : row.front());
            trace.samples.emplace_back(row[out], ac ? row[out + 1] : 0);
        }
        raw >> std::ws;
        check(raw.eof() && !raw.bad(), "Unexpected extra ngspice data");
    }
    const SpiceWaveform wave(trace.axis, trace.samples);
    Metrics metrics;
    if (op) {
        metrics["dc_v"] = row[out];
        if (!b.source.empty())
            metrics["power_w"] = -row[column("v(" + b.positive_node + ")")] * row[column("i(" + b.source + ")")];
    } else if (ac) {
        check(trace.axis.front() == b.start && std::abs(trace.axis.back() / b.stop - 1) < 1e-8,
              "Incorrect AC interval");
        const auto cutoff = wave.bandwidth();
        check(cutoff.has_value(), "No half-power crossing");
        metrics["gain"] = std::abs(trace.samples.front());
        metrics["cutoff_hz"] = *cutoff;
    } else {
        // The solver takes adaptive steps. Use the same time grid for all models.
        check(trace.axis.front() == 0 && trace.axis.back() >= b.stop, "Incomplete transient interval");
        ModelTrace grid;
        std::vector<double> volts;
        for (std::size_t i = 0; i < b.points; ++i) {
            const double t = b.stop * (static_cast<double>(i) / (b.points - 1));
            grid.axis.push_back(t);
            volts.push_back(wave.at(t).real());
            grid.samples.emplace_back(volts.back());
        }
        const SpiceWaveform response(grid.axis, volts);
        const auto settled = response.settling_time(b.settling_target, b.settling_tolerance);
        check(settled.has_value(), "The model did not settle");
        metrics["overshoot_v"] = response.overshoot();
        metrics["settling_s"] = *settled;
        trace = std::move(grid);
    }
    return metrics;
}
} // namespace detail

ModelSweep step_models(const ModelBench& bench, const std::map<std::string, std::string>& models,
                       const std::string& baseline, const std::string& rank_by, bool descending) {
    const auto card = analysis_card(bench);
    ModelSweep sweep;
    auto evaluate = [&](const std::string& id, std::string_view cards) {
        sweep.ranking.push_back(id);
        auto metrics = simulate(bench, card, cards, sweep.traces[id]);
        check(metrics.contains(rank_by), "Unknown ranking metric");
        check(sweep.traces.at(id).axis == sweep.traces.begin()->second.axis, "Different model grids");
        return metrics;
    };
    sweep.table = compare_models(bench.cards, models, baseline, evaluate);
    const auto& rows = sweep.table.rows;
    std::stable_sort(sweep.ranking.begin(), sweep.ranking.end(), [&](const auto& a, const auto& b) {
        const double x = rows.at(a).at(rank_by), y = rows.at(b).at(rank_by);
        return descending ? x > y : x < y;
    });
    return sweep;
}
} // namespace kr::wca
