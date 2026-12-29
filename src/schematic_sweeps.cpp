// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/schematic_sweeps.hpp"

#include "kr/board_input.hpp"
#include "kr/schematic_writer.hpp"
#include "kr/spice_sim.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {
using Json = detail::JsonValue;
using Kind = Json::Kind;

void check(bool ok, const char* error) {
    if (!ok) throw std::invalid_argument(error);
}

std::ostringstream stream() {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    return out;
}

std::string circuit_hash(const SweepSource& source) {
    // The length separates adjacent names. Each sheet digest has 64 digits.
    auto bytes = stream();
    bytes << source.root.size() << ':' << source.root;
    for (const auto& [name, sheet] : source.sheets)
        bytes << name.size() << ':' << name << input_sha256(sheet);
    return input_sha256(bytes.str());
}

bool text_ok(const std::string& s) {
    return !s.empty() && s.size() <= 256 &&
           std::none_of(s.begin(), s.end(), [](unsigned char c) { return c < 32; });
}

void validate(const SchematicSweep& spec) {
    for (const auto* hash : {&spec.circuit_sha256, &spec.model_sha256})
        check(hash->size() == 64 && hash->find_first_not_of("0123456789abcdef") == std::string::npos,
              "Invalid sweep digest");
    check(text_ok(spec.reference) && !spec.values.empty() && spec.values.size() <= 64,
          "Specify one component and 1 to 64 trial values");
    for (double v : spec.values) check(std::isfinite(v), "Invalid trial value");
    check(!spec.tabs.empty() && spec.tabs.size() <= 16, "Specify 1 to 16 tabs");
    for (const auto& t : spec.tabs) {
        const bool time = t.analysis.starts_with(".tran ");
        check(text_ok(t.label) && text_ok(t.analysis) &&
              (time || t.analysis.starts_with(".ac lin ") || t.analysis.starts_with(".ac dec ")),
              "Specify a tab label and one AC or transient analysis");
        check(std::isfinite(t.x1) && std::isfinite(t.x2) && t.x1 >= 0 && t.x2 >= 0 && t.x1 != t.x2,
              "Specify two different cursor positions");
        check(t.harmonics <= 64 && std::isfinite(t.fundamental_hz) &&
              (t.harmonics ? time && t.fundamental_hz > 0 : t.fundamental_hz == 0),
              "Use a positive fundamental and up to 64 terms for a transient analysis");
        check(!t.probes.empty() && t.probes.size() <= 16 && t.plot_points <= 100000 &&
              t.plot_points >= 2 + t.probes.size() * (time ? 2 : 4), "Invalid probe count or plot limit");
        for (const auto& p : t.probes)
            check(text_ok(p.name) && (p.pin.empty() || text_ok(p.pin)) && std::isfinite(p.threshold_v),
                  "Invalid probe");
    }
}

const Json& field(const Json& object, const char* key, Kind kind) {
    const auto it = object.obj_val.find(key);
    check(it != object.obj_val.end() && it->second.kind == kind, "Missing or invalid sweep field");
    return it->second;
}

std::size_t count(const Json& object, const char* key) {
    const auto& n = field(object, key, Kind::Number);
    check(n.is_int && n.int_val >= 0 && n.int_val <= 100000, "Invalid sweep count");
    return static_cast<std::size_t>(n.int_val);
}
}  // namespace

SchematicSweep bind_schematic_sweep(const SweepSource& source, std::string reference,
                                    std::vector<double> values, std::vector<SweepTab> tabs) {
    SchematicSweep spec{circuit_hash(source), input_sha256(source.model), std::move(reference),
                        std::move(values), std::move(tabs)};
    validate(spec);
    return spec;
}

bool SweepResult::stale(const SweepSource& source) const {
    return spec.circuit_sha256 != circuit_hash(source) || spec.model_sha256 != input_sha256(source.model);
}

std::string schematic_sweep_json(const SchematicSweep& spec) {
    validate(spec);
    auto out = stream();
    out << R"({"version":1,"circuit_sha256":")" << spec.circuit_sha256
        << R"(","model_sha256":")" << spec.model_sha256 << R"(","reference":)"
        << std::quoted(spec.reference) << R"(,"values":[)";
    for (std::size_t i = 0; i < spec.values.size(); ++i) out << (i ? "," : "") << spec.values[i];
    out << R"(],"tabs":[)";
    for (const auto& t : spec.tabs) {
        if (&t != &spec.tabs.front()) out << ',';
        out << R"({"label":)" << std::quoted(t.label) << R"(,"analysis":)" << std::quoted(t.analysis)
            << R"(,"x1":)" << t.x1 << R"(,"x2":)" << t.x2 << R"(,"fundamental_hz":)" << t.fundamental_hz
            << R"(,"harmonics":)" << t.harmonics << R"(,"plot_points":)" << t.plot_points << R"(,"probes":[)";
        for (const auto& p : t.probes) {
            if (&p != &t.probes.front()) out << ',';
            out << R"({"name":)" << std::quoted(p.name) << R"(,"pin":)" << std::quoted(p.pin)
                << R"(,"threshold_v":)" << p.threshold_v << '}';
        }
        out << "]}";
    }
    out << "]}";
    return out.str();
}

SchematicSweep parse_schematic_sweep(std::string_view json) {
    check(json.size() <= 512 * 1024, "Sweep sidecar exceeds 512 KiB");
    Json root;
    std::string error;
    if (!detail::StrictJsonParser(json).parse(root, error)) throw std::invalid_argument(error);
    check(count(root, "version") == 1, "Unknown sweep version");
    SchematicSweep spec;
    spec.circuit_sha256 = field(root, "circuit_sha256", Kind::String).str_val;
    spec.model_sha256 = field(root, "model_sha256", Kind::String).str_val;
    spec.reference = field(root, "reference", Kind::String).str_val;
    for (const auto& v : field(root, "values", Kind::Array).arr_val) {
        check(v.kind == Kind::Number, "Expected a numeric trial value");
        spec.values.push_back(v.num_val);
    }
    for (const auto& tab : field(root, "tabs", Kind::Array).arr_val) {
        auto& t = spec.tabs.emplace_back();
        t.label = field(tab, "label", Kind::String).str_val;
        t.analysis = field(tab, "analysis", Kind::String).str_val;
        t.x1 = field(tab, "x1", Kind::Number).num_val;
        t.x2 = field(tab, "x2", Kind::Number).num_val;
        t.fundamental_hz = field(tab, "fundamental_hz", Kind::Number).num_val;
        t.harmonics = count(tab, "harmonics");
        t.plot_points = count(tab, "plot_points");
        for (const auto& p : field(tab, "probes", Kind::Array).arr_val)
            t.probes.push_back({field(p, "name", Kind::String).str_val, field(p, "pin", Kind::String).str_val,
                                field(p, "threshold_v", Kind::Number).num_val});
    }
    validate(spec);
    return spec;
}

std::vector<SweepHarmonic> sweep_fourier(std::span<const double> seconds, std::span<const double> volts,
                                         double fundamental_hz, std::size_t harmonics) {
    check(seconds.size() == volts.size() && seconds.size() >= 3 && harmonics && harmonics <= 64 &&
          std::isfinite(fundamental_hz) && fundamental_hz > 0, "Invalid Fourier input");
    const double step = seconds[1] - seconds[0];
    check(step > 0 && std::isfinite(step), "Invalid Fourier time step");
    for (std::size_t i = 0; i < seconds.size(); ++i)
        check(std::isfinite(volts[i]) && std::abs(seconds[i] - (seconds[0] + i * step)) <= 1e-7 * step,
              "Use finite samples at uniform intervals");

    const double cycles_per_sample = fundamental_hz * step;
    check(cycles_per_sample * harmonics < 0.5, "The last harmonic must be below the Nyquist frequency");
    auto n = seconds.size();
    // The transient solver includes the stop time. Do not count a cycle boundary twice.
    const auto coherent = [&](std::size_t size) {
        const double cycles = cycles_per_sample * size;
        return cycles >= 0.5 && std::abs(cycles - std::round(cycles)) < 1e-8;
    };
    if (!coherent(n)) --n;
    check(coherent(n), "Use a whole number of periods for the Fourier analysis");
    std::vector<SweepHarmonic> result;
    for (std::size_t h = 1; h <= harmonics; ++h) {
        std::complex<double> sum{};
        const double omega = -2 * std::numbers::pi * h * cycles_per_sample;
        for (std::size_t i = 0; i < n; ++i) sum += volts[i] * std::polar(1., omega * i);
        result.push_back({fundamental_hz * h, 2 * std::abs(sum) / n, std::arg(sum)});
    }
    return result;
}

namespace {
std::string resolve(const ExtractedSchematicNetlist& circuit, const SweepProbe& probe) {
    std::string net;
    for (const auto& part : circuit.components) {
        if (part.dnp) continue;
        for (const auto& pin : part.pins) {
            if (probe.pin.empty() ? pin.net_name == probe.name :
                part.reference == probe.name && pin.number == probe.pin) {
                check(net.empty() || net == pin.net_name, "Ambiguous probe pin");
                net = pin.net_name;
            }
        }
    }
    check(!net.empty() && net.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                                "0123456789_./:+-") == std::string::npos,
          "Unknown or invalid schematic probe");
    return net;
}

std::vector<double> ordinates(const SpiceProbe& probe, bool ac) {
    std::vector<double> volts;
    volts.reserve(probe.samples.size());
    for (auto v : probe.samples) volts.push_back(ac ? std::abs(v) : v.real());
    return volts;
}

struct PreparedTab {
    std::vector<std::string> nets;
    std::map<std::string, std::size_t> channels;
    std::unique_ptr<PreparedSpice> simulation;

    PreparedTab(const ExtractedSchematicNetlist& circuit, const std::string& model,
                const SweepTab& tab, std::size_t threads) {
        std::string deck = model + "\n" + tab.analysis + "\n.probe";
        // A pin and a net can select the same signal with two different thresholds.
        for (const auto& p : tab.probes) {
            nets.push_back(resolve(circuit, p));
            if (channels.emplace(nets.back(), channels.size()).second) deck += " " + nets.back();
        }
        SpiceOptions options;
        options.schematic = &circuit;
        options.max_points = std::numeric_limits<std::size_t>::max();
        simulation = std::make_unique<PreparedSpice>(deck, options, threads);
    }
};

std::vector<SweepTrace> analyse(PreparedTab& prepared, const SweepTab& tab,
                                const SpiceParameter& change, std::size_t& remaining) {
    const auto& nets = prepared.nets;
    const auto& channels = prepared.channels;
    const auto full = prepared.simulation->run(std::span(&change, 1));
    check(full.passed && full.probes.size() == channels.size(), "The SPICE trial failed");
    check(full.axis.size() <= 200000, "The trial exceeds 200000 samples");
    check(full.axis.size() <= remaining / nets.size(), "The sweep exceeds eight million probe samples");
    remaining -= full.axis.size() * nets.size();
    const bool ac = tab.analysis.starts_with(".ac ");
    const auto rows = spice_plot_rows(full, tab.plot_points, ac);
    const bool log = tab.analysis.starts_with(".ac dec ");
    std::vector<SweepTrace> traces;
    for (std::size_t i = 0; i < nets.size(); ++i) {
        auto& trace = traces.emplace_back();
        trace.net = nets[i];
        const auto channel = channels.at(trace.net);
        trace.x = full.axis;
        trace.volts = ordinates(full.probes.at(channel), ac);
        if (rows.empty()) {
            trace.plot_x = trace.x;
            trace.plot_v = trace.volts;
        } else {
            for (auto row : rows) {
                trace.plot_x.push_back(trace.x[row]);
                trace.plot_v.push_back(trace.volts[row]);
            }
        }
        const SpiceWaveform wave(trace.x, trace.volts, log);
        trace.dx = tab.x2 - tab.x1;
        trace.dy = wave.at(tab.x2).real() - wave.at(tab.x1).real();
        trace.slope = trace.dy / trace.dx;
        check(std::isfinite(trace.slope), "Invalid cursor slope");
        trace.crossing = wave.crossing(tab.probes[i].threshold_v);
        if (ac) trace.cutoff_hz = wave.bandwidth();
        if (tab.harmonics)
            trace.spectrum = sweep_fourier(trace.x, trace.volts, tab.fundamental_hz, tab.harmonics);
    }
    return traces;
}
}  // namespace

SweepResult run_schematic_sweep(const SweepSource& source, const SchematicSweep& spec, std::size_t threads) {
    validate(spec);
    SweepResult result{spec, {}, {}};
    if (result.stale(source)) return result;
    auto circuit = extract_schematic_netlist_memory(source.root, source.sheets);
    const auto matches = [&](const auto& c) { return !c.dnp && c.reference == spec.reference; };
    const auto fitted = std::count_if(circuit.components.begin(), circuit.components.end(), matches);
    std::vector<PreparedTab> tabs;
    tabs.reserve(spec.tabs.size());
    std::string error;
    try {
        check(fitted == 1, "Specify one fitted component");
        auto& part = *std::find_if(circuit.components.begin(), circuit.components.end(), matches);
        check(std::string_view("RrLlCc").find(part.reference.front()) != std::string_view::npos,
              "Specify a resistor, inductor or capacitor");
        // The nominal text can be a placeholder. The trial supplies this value.
        const auto first = std::find_if(spec.values.begin(), spec.values.end(), [](double v) { return v > 0; });
        check(first != spec.values.end(), "Specify a positive SPICE value");
        auto number = stream();
        number << *first;
        part.value = number.str();
        for (const auto& tab : spec.tabs)
            tabs.emplace_back(circuit, source.model, tab, threads);
    } catch (const std::runtime_error& e) {
        error = e.what();
    } catch (const std::invalid_argument& e) {
        error = e.what();
    }
    if (!error.empty()) {
        for (double value : spec.values) result.trials.push_back({value, error, {}});
        return result;
    }
    std::size_t remaining = 8000000;
    for (double value : spec.values) {
        SweepTrial trial{value, {}, {}};
        try {
            auto available = remaining;
            const SpiceParameter change{spec.reference, value};
            for (std::size_t i = 0; i < tabs.size(); ++i)
                trial.tabs.push_back(analyse(tabs[i], spec.tabs[i], change, available));
            remaining = available;
        } catch (const std::runtime_error& e) {
            trial = {value, e.what(), {}};
        } catch (const std::invalid_argument& e) {
            trial = {value, e.what(), {}};
        }
        result.trials.push_back(std::move(trial));
    }
    for (const auto& tab : tabs) result.preparations.push_back(tab.simulation->counts());
    return result;
}

namespace {
std::string xml(std::string_view label) {
    std::string escaped;
    for (char c : label) {
        if (c == '&') escaped += "&amp;";
        else if (c == '<') escaped += "&lt;";
        else if (c == '>') escaped += "&gt;";
        else escaped += c;
    }
    return escaped;
}

std::string axis_unit(const SweepTab& tab) {
    return tab.analysis.starts_with(".tran ") ? "s" : "Hz";
}
}  // namespace

std::string schematic_sweep_csv(const SweepSource& source, const SweepResult& result) {
    check(!result.stale(source), "The sweep is stale");
    auto out = stream();
    out << "tab,component,value_SI,net,x_unit,x,voltage_V,threshold_V,status,crossing,dx,dy_V,slope,cutoff_Hz\n";
    for (const auto& trial : result.trials) {
        if (!trial.error.empty()) continue;
        for (std::size_t i = 0; i < trial.tabs.size(); ++i) {
            const auto& tab = result.spec.tabs.at(i);
            for (std::size_t j = 0; j < trial.tabs[i].size(); ++j) {
                const auto& trace = trial.tabs[i][j];
                for (std::size_t k = 0; k < trace.x.size(); ++k) {
                    out << std::quoted(tab.label, '"', '"') << ',' << std::quoted(result.spec.reference, '"', '"')
                        << ',' << trial.value << ',' << trace.net << ',' << axis_unit(tab) << ',' << trace.x[k]
                        << ',' << trace.volts.at(k) << ',' << tab.probes.at(j).threshold_v << ','
                        << trace.threshold_status() << ',';
                    if (trace.crossing) out << *trace.crossing;
                    out << ',' << trace.dx << ',' << trace.dy << ',' << trace.slope << ',';
                    if (trace.cutoff_hz) out << *trace.cutoff_hz;
                    out << '\n';
                }
            }
        }
    }
    return out.str();
}

std::string schematic_sweep_svg(const SweepSource& source, const SweepResult& result, std::size_t tab) {
    check(!result.stale(source), "The sweep is stale");
    const auto& settings = result.spec.tabs.at(tab);
    const bool log = settings.analysis.starts_with(".ac dec ");
    const auto scale = [log](double x) { return log ? std::log10(x) : x; };
    double lo = std::numeric_limits<double>::infinity(), hi = -lo, first = lo, last = hi;
    std::size_t count = 0;
    for (const auto& trial : result.trials) {
        if (!trial.error.empty()) continue;
        for (const auto& trace : trial.tabs.at(tab)) {
            check(!trace.plot_v.empty() && !trace.plot_x.empty(), "Empty plot series");
            ++count;
            const auto [a, b] = std::minmax_element(trace.plot_v.begin(), trace.plot_v.end());
            lo = std::min(lo, *a);
            hi = std::max(hi, *b);
            first = std::min(first, trace.plot_x.front());
            last = std::max(last, trace.plot_x.back());
        }
    }
    check(count && last > first, "No traces to plot");
    auto out = stream();
    out << R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 960 )" << 440 + 20 * count
        << R"(" font-family="sans-serif" font-size="14"><rect width="100%" height="100%" fill="white"/>)"
        << R"(<text x="60" y="24">)" << xml(settings.label) << " (V)</text>"
        << R"(<path d="M60 50V360H900" fill="none" stroke="black"/>)"
        << R"(<text x="60" y="46">)" << hi << R"(</text><text x="60" y="378">)" << lo
        << R"(</text><text x="60" y="404">)" << first << " to " << last << ' ' << axis_unit(settings)
        << (log ? " (log)" : "") << "</text>";
    std::size_t row = 0;
    for (const auto& trial : result.trials) {
        if (!trial.error.empty()) continue;
        for (const auto& trace : trial.tabs.at(tab)) {
            const auto color = "hsl(" + std::to_string((137 * row) % 360) + ",80%,32%)";
            out << "<polyline fill=\"none\" stroke=\"" << color << "\" points=\"";
            for (std::size_t k = 0; k < trace.plot_x.size(); ++k) {
                const double x = (scale(trace.plot_x[k]) - scale(first)) / (scale(last) - scale(first));
                const double y = hi == lo ? 0.5 : (trace.plot_v.at(k) - lo) / (hi - lo);
                out << 60 + 840 * x << ',' << 360 - 310 * y << ' ';
            }
            out << "\"/><text x=\"60\" y=\"" << 430 + 20 * row++ << "\" fill=\"" << color << "\">"
                << xml(result.spec.reference) << " = " << trial.value << " SI, " << xml(trace.net)
                << ", " << trace.threshold_status() << "</text>";
        }
    }
    out << "</svg>";
    return out.str();
}
}  // namespace kr
