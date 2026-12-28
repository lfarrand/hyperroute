// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/em3d_regime.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

#include "kr/cli.hpp"
#include "kr/input_facts.hpp"
#include "kr/kicad_pcb.hpp"
#include "strict_json.hpp"

namespace kr {
namespace {

using Json = detail::JsonValue;
using Kind = Json::Kind;
using Number = std::optional<double>;

const Json& field(const Json& object, const std::string& key, Kind kind) {
    static const Json missing;
    if (object.kind != Kind::Object) throw std::invalid_argument("Expected a JSON object.");
    const auto it = object.obj_val.find(key);
    if (it == object.obj_val.end() || it->second.kind == Kind::Null) return missing;
    if (it->second.kind != kind) throw std::invalid_argument("Incorrect type for " + key);
    return it->second;
}

double checked(double value) {
    if (!std::isfinite(value)) throw std::invalid_argument("Calculation exceeds the numeric range.");
    return value == 0 ? 0 : value;
}

Number number(const Json& object, const std::string& key, bool allow_zero = false) {
    const auto& value = field(object, key, Kind::Number);
    if (value.kind == Kind::Null) return {};
    if (value.num_val < 0 || (!allow_zero && value.num_val == 0))
        throw std::invalid_argument("Out of range: " + key);
    return checked(value.num_val);
}

constexpr long long max_exact = 9007199254740991LL;

long long count(const Json& value) {
    if (!value.is_int || value.int_val <= 0 || value.int_val > max_exact)
        throw std::invalid_argument("Expected an exact positive integer count.");
    return value.int_val;
}

struct Advice {
    std::string_view regime = "unknown";
    std::string_view method = "unknown";
    Number length_mm, ratio, bandwidth_hz, wavelengths;
    Number frequency, rise, slew, er, area;
    std::vector<std::string_view> triggers;
    std::vector<std::string_view> missing;
};

void measure(const KiCadPcb& board, const Json& request, Advice& a, const std::string& kind) {
    const auto& nets = field(request, "nets", Kind::Array).arr_val;
    if (nets.empty()) a.missing.push_back("nets");
    std::set<std::string> seen;
    for (const auto& net : nets) {
        if (net.kind != Kind::String) throw std::invalid_argument("Each entry in nets must be a string.");
        const auto& name = net.str_val;
        if (name.empty() || std::any_of(name.begin(), name.end(), [](unsigned char c) { return c < 32; }) ||
            !seen.insert(name).second)
            throw std::invalid_argument("Supply distinct, nonempty net names.");
    }
    double total = 0;
    bool missing_pad = false;
    for (const auto& name : seen) {
        double length = 0;
        double width = std::numeric_limits<double>::max();
        auto track = [&](const auto& item) {
            length += item.length_um();
            width = std::min(width, item.width_um);
        };
        for (const auto* s : board.segments_on_net(name)) track(*s);
        for (const auto* arc : board.arcs_on_net(name)) track(*arc);
        if (!(length > 0 && width > 0)) {
            a.missing.push_back("routed copper");
            return;
        }
        // Full board thickness bounds the barrel length of a blind via too.
        const auto vias = board.vias_on_net(name);
        if (!vias.empty()) {
            const double thickness = board.stackup.board_thickness_um.value_or(0);
            if (thickness <= 0) {
                a.missing.push_back("board thickness");
                return;
            }
            length += static_cast<double>(vias.size()) * thickness;
        }
        const auto pads = board.pads_on_net(name);
        if (pads.empty() && kind == "connector" && !missing_pad) {
            a.missing.push_back("connector pad");
            missing_pad = true;
        }
        for (const auto* pad : pads) {
            const double span = std::max(pad->size_um.x, pad->size_um.y);
            a.ratio = std::max(a.ratio.value_or(0), checked(span / width));
        }
        // Loop nets are in series. Parallel signal legs share the longest delay.
        total = kind == "loop" ? total + length : std::max(total, length);
    }
    if (total > 0) a.length_mm = checked(total / 1000);
}

Advice classify(const KiCadPcb& board, const Json& request) {
    Advice a;
    const auto& kind = field(request, "kind", Kind::String).str_val;
    if (kind.empty()) a.missing.push_back("kind");
    else if (kind != "net" && kind != "loop" && kind != "connector")
        throw std::invalid_argument("Expected net, loop or connector.");
    measure(board, request, a, kind);
    a.frequency = number(request, "frequency_hz", true);
    a.rise = number(request, "rise_ns");
    a.slew = number(request, "di_dt_a_ns", true);
    a.er = number(request, "effective_er");
    a.area = number(request, "loop_area_mm2");
    const auto& plane = field(request, "reference_continuous", Kind::Bool);
    if (!a.frequency) a.missing.push_back("frequency_hz");
    if (!a.rise) a.missing.push_back("rise_ns");
    if (!a.slew) a.missing.push_back("di_dt_a_ns");
    if (!a.er) a.missing.push_back("effective_er");
    if (a.er && *a.er < 1) throw std::invalid_argument("effective_er must be at least one.");
    if (kind == "loop" && !a.area) a.missing.push_back("loop_area_mm2");
    if (plane.kind == Kind::Null) a.missing.push_back("reference_continuous");
    if (!a.missing.empty()) return a;

    // Use the 10-90% edge bandwidth even for a low repetition rate.
    a.bandwidth_hz = checked(std::max(*a.frequency, 0.35e9 / *a.rise));
    a.wavelengths = checked(*a.length_mm * std::sqrt(*a.er) * *a.bandwidth_hz / 299792458000.0);
    const bool distributed = *a.wavelengths >= 0.05;
    const bool fast = *a.rise <= 1 || *a.bandwidth_hz >= 1e8;
    const bool wide = a.ratio && *a.ratio >= 2;
    const bool loop = kind == "loop";
    const bool launch = kind == "connector";
    const bool high_slew = *a.slew >= 0.1;
    const bool large_loop = a.area && *a.area >= 25;
    if (distributed) a.triggers.push_back("l/lambda >= 0.05");
    if (*a.rise <= 1) a.triggers.push_back("rise time <= 1 ns");
    if (*a.bandwidth_hz >= 1e8) a.triggers.push_back("bandwidth >= 100 MHz");
    if (high_slew) a.triggers.push_back("di/dt >= 0.1 A/ns");
    if (wide) a.triggers.push_back("pad/trace >= 2");
    if (large_loop) a.triggers.push_back("loop area >= 25 mm2");
    if (!plane.bool_val) a.triggers.push_back("reference plane discontinuity");
    if (launch) a.triggers.push_back("connector launch");
    if (loop) a.triggers.push_back("switching loop");

    if (((fast || distributed) && (launch || (wide && !loop) || !plane.bool_val)) ||
        (distributed && (loop || high_slew || large_loop))) {
        a.regime = "full_wave";
        a.method = "3D full-wave cutout + coupled SPICE (560/561/563/564)";
    } else if (loop || high_slew || large_loop || !plane.bool_val) {
        a.regime = "quasi_static";
        a.method = "3D quasi-static R/L + coupled SPICE (562/404)";
    } else if (distributed || fast || launch) {
        a.regime = "pex";
        a.method = "2D PEX + SPICE (403/404)";
    } else {
        a.regime = "lumped";
        a.method = "Lumped circuit SPICE (404)";
        a.triggers.push_back("l/lambda < 0.05, bandwidth < 100 MHz, di/dt < 0.1 A/ns and continuous reference");
    }
    return a;
}

struct Range {
    double low = std::numeric_limits<double>::max();
    double high = 0;
    void include(double value) {
        low = std::min(low, value);
        high = std::max(high, value);
    }
};

struct Budget {
    long long points = 1;
    std::size_t samples = 0;
    Range elements, peak_mib, total_seconds;
    Number max_mib, max_seconds;
};

Budget estimate(const Json& request, std::string_view regime) {
    Budget b;
    for (const auto& axis : field(request, "geometry_steps", Kind::Array).arr_val) {
        const auto n = count(axis);
        if (b.points > max_exact / n) throw std::invalid_argument("Too many sweep points.");
        b.points *= n;
    }
    b.max_mib = number(request, "max_mib", true);
    b.max_seconds = number(request, "max_seconds", true);
    // The caller supplies comparable local runs, one solve per record.
    // A serial sweep multiplies wall time, never peak memory or mesh size.
    for (const auto& run : field(request, "runs", Kind::Array).arr_val) {
        if (regime == "unknown" || field(run, "regime", Kind::String).str_val != regime) continue;
        const auto& elements = field(run, "elements", Kind::Number);
        const auto memory = number(run, "peak_mib");
        const auto elapsed = number(run, "seconds");
        if (elements.kind == Kind::Null || !memory || !elapsed) continue;
        b.elements.include(static_cast<double>(count(elements)));
        b.peak_mib.include(*memory);
        b.total_seconds.include(checked(*elapsed * static_cast<double>(b.points)));
        ++b.samples;
    }
    return b;
}

std::string html(std::string_view text) {
    std::string page = "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\">"
                       "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
                       "<title>Simulation triage</title><style>pre{white-space:pre-wrap;overflow-wrap:anywhere}</style>"
                       "<h1>Simulation triage</h1><pre>";
    for (const char c : text) {
        if (c == '&') page += "&amp;";
        else if (c == '<') page += "&lt;";
        else if (c == '>') page += "&gt;";
        else page += c;
    }
    return page + "</pre></html>\n";
}

std::string render(const Json& request, const Advice& a, const Budget& b, std::string_view format) {
    const bool json = format == "json";
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(json ? std::numeric_limits<double>::max_digits10 : 8);
    if (json) out << R"({"schema":"kr.em3d.triage","schema_version":1,"nets":[)";
    else out << "Nets: ";
    const auto& nets = field(request, "nets", Kind::Array).arr_val;
    for (std::size_t i = 0; i < nets.size(); ++i) {
        if (i) out << ", ";
        out << std::quoted(nets[i].str_val);
    }
    if (json) out << "],\"regime\":\"" << a.regime << "\",\"method\":\"" << a.method << '"';
    else out << "\nRegime: " << a.regime << "\nMethod: " << a.method;
    auto label = [&](std::string_view key) {
        if (json) out << ",\"" << key << "\":";
        else out << '\n' << key << ": ";
    };
    auto list = [&](std::string_view key, const std::vector<std::string_view>& items) {
        if (!json && items.empty()) return;
        label(key);
        if (json) out << '[';
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (i) out << (json ? "," : "\n  ");
            if (json) out << std::quoted(items[i]);
            else out << items[i];
        }
        if (json) out << ']';
    };
    list("triggers", a.triggers);
    list("missing", a.missing);
    auto metric = [&](std::string_view key, Number value) {
        label(key);
        if (value) out << *value;
        else out << (json ? "null" : "unknown");
    };
    metric("length_mm", a.length_mm);
    metric("pad_trace_ratio", a.ratio);
    metric("frequency_hz", a.frequency);
    metric("rise_ns", a.rise);
    metric("di_dt_a_ns", a.slew);
    metric("effective_er", a.er);
    if (a.area) metric("loop_area_mm2", a.area);
    metric("bandwidth_hz", a.bandwidth_hz);
    metric("l_over_lambda", a.wavelengths);
    if (json) out << ",\"sweep\":{\"points\":";
    else out << "\n\nSerial geometry sweep\npoints: ";
    out << b.points;
    label("matching_runs");
    out << b.samples;
    auto range = [&](std::string_view key, const Range& r) {
        label(key);
        if (!b.samples) out << (json ? "null" : "unknown");
        else out << '[' << r.low << (json ? "," : " .. ") << r.high << ']';
    };
    range("elements", b.elements);
    range("peak_mib", b.peak_mib);
    range("total_seconds", b.total_seconds);
    if (b.max_mib) metric("max_mib", b.max_mib);
    if (b.max_seconds) metric("max_seconds", b.max_seconds);
    std::vector<std::string_view> warnings;
    if (!b.samples) warnings.push_back("Cost unknown. Supply comparable local runs for this regime.");
    if (b.max_mib && b.peak_mib.high > *b.max_mib) warnings.push_back("Peak memory can exceed max_mib.");
    if (b.max_seconds && b.total_seconds.high > *b.max_seconds)
        warnings.push_back("Total wall time can exceed max_seconds.");
    if (b.samples && !warnings.empty())
        warnings.push_back("Sweep circuit parameters first. Narrow the geometry sweep.");
    list("warnings", warnings);
    if (json) out << "}}";
    out << '\n';
    return format == "html" ? html(out.str()) : out.str();
}

std::string read_input(std::istream& in) {
    std::string bytes;
    char buffer[16384];
    while (in.read(buffer, sizeof buffer) || in.gcount()) {
        const auto n = static_cast<std::size_t>(in.gcount());
        if (n > InputBudget{}.bytes - bytes.size()) throw std::length_error("Triage input is too large.");
        bytes.append(buffer, n);
    }
    if (!in.eof() || in.bad()) throw std::runtime_error("Cannot read triage input.");
    return bytes;
}

std::string read_path(const std::string& name) {
    const std::filesystem::path path(std::u8string(name.begin(), name.end()));
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open " + name);
    return read_input(in);
}

}  // namespace

std::string em3d_regime_report(const KiCadPcb& board, std::string_view request_json, std::string_view format) {
    if (format != "json" && format != "text" && format != "html")
        throw std::invalid_argument("Expected text, json or html.");
    Json request;
    std::string error;
    if (!detail::StrictJsonParser(request_json).parse(request, error))
        throw std::invalid_argument(error);
    const auto advice = classify(board, request);
    return render(request, advice, estimate(request, advice.regime), format);
}

int run_sim_triage(const std::vector<std::string>& args, std::istream& input,
                   std::ostream& out, std::ostream& err) {
    const bool standalone = args.size() >= 2 && args.size() <= 3 && args[0] == "--sim-triage";
    const bool help = standalone && args.size() == 2 && args[1] == "--help";
    const bool files = (args.size() == 4 || args.size() == 5) &&
        ((args[0] == "--pcb-in" && args[2] == "--sim-triage") ||
         (args[0] == "--sim-triage" && args[2] == "--pcb-in"));
    const auto valid_path = [](const std::string& s) { return !s.empty() && !s.starts_with('-'); };
    const auto format = args.size() == 3 || args.size() == 5 ? std::string_view(args.back()) : "text";
    if ((!standalone && !files) || !valid_path(args[1]) || (files && !valid_path(args[3])) ||
        (format != "text" && format != "json" && format != "html")) {
        (help ? out : err) << "Usage: hyperroute --sim-triage board.kicad_pcb [text|json|html] < request.json\n"
            "       hyperroute --pcb-in board.kicad_pcb --sim-triage request.json [text|json|html]\n"
            "Supply kind (net, loop or connector), nets, frequency_hz, rise_ns, di_dt_a_ns, effective_er,\n"
            "reference_continuous and loop_area_mm2 for loops. Optional sweep fields are geometry_steps,\n"
            "max_mib, max_seconds and runs (regime, elements, peak_mib, seconds).\n";
        return help ? kExitOk : kExitUsage;
    }
    try {
        const bool board_first = standalone || args[0] == "--pcb-in";
        const auto board = read_kicad_pcb(read_path(args[board_first ? 1 : 3]));
        const auto request = files ? read_path(args[board_first ? 3 : 1]) : read_input(input);
        out << em3d_regime_report(board, request, format);
        return out ? kExitOk : kExitError;
    } catch (const std::exception& e) {
        err << "Simulation triage: " << e.what() << '\n';
        return kExitError;
    }
}

}  // namespace kr
