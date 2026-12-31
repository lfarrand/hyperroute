// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/switching_stress.hpp"
#include "kr/spice_sim.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace kr {

SwitchingBoundaryReport audit_switching_boundaries(const gate_drive::BootstrapResult& balance,
    std::span<const gate_drive::Commutation> points) {
    SwitchingBoundaryReport report;
    bool complete = balance.assessed && !points.empty();
    bool pass = !balance.uvlo && !balance.starvation;
    for (const auto& point : points) {
        auto& corner = report.corners.emplace_back();
        corner.zvs = gate_drive::zvs(point);
        const auto& z = corner.zvs;
        if (!z.assessed) {
            complete = false;
            continue;
        }
        corner.minimum_a = std::max(z.minimum_a, z.energy_minimum_a.value_or(0));
        corner.current_margin_a = *point.current_a - *corner.minimum_a;
        if (z.minimum_dead_s) corner.dead_time_margin_s = point.dead_s - *z.minimum_dead_s;
        pass = pass && z.zero_voltage;
    }
    if (complete) report.verdict = pass ? "pass" : "fail";
    return report;
}

std::string switching_stress_verdict(std::span<const StressCorner> corners) {
    bool inside = !corners.empty(), over = !corners.empty();
    for (const auto& c : corners) {
        if (c.clamped || !std::isfinite(c.margin_v) || !std::isfinite(c.dead_time_margin_s))
            return "unresolved";
        inside = inside && c.margin_v > 0 && c.dead_time_margin_s > 0;
        over = over && c.margin_v < 0;
    }
    if (inside) return "pass";
    return over ? "fail" : "unresolved";
}

namespace {
namespace fs = std::filesystem;

void check(bool valid, const char* message) {
    if (!valid) throw std::invalid_argument(message);
}

std::ostringstream stream() {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(17);
    return s;
}

double canonical(double x) {
    return x == 0 ? 0 : x;
}

std::string lower(std::string text) {
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
    return text;
}

bool name(const std::string& s) {
    return !s.empty() && s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_") == std::string::npos;
}

// Accept numeric cards only. Rebuild them so a model cannot supply commands,
// filenames, analyses or random expressions to the local simulator.
double value(std::string_view word) {
    double x = 0;
    const auto end = word.data() + word.size();
    const auto parsed = kr::from_chars_double(word.data(), end, x);
    check(parsed.ec == std::errc{}, "Expected a numeric SPICE value");
    const auto suffix = word.substr(static_cast<std::size_t>(parsed.ptr - word.data()));
    if (!suffix.empty()) {
        constexpr std::string_view units = "fpnumk";
        constexpr std::array scales{1e-15, 1e-12, 1e-9, 1e-6, 1e-3, 1e3};
        const auto i = units.find(suffix);
        check(suffix == "meg" || (suffix.size() == 1 && i < scales.size()), "Unknown SPICE suffix");
        x *= suffix == "meg" ? 1e6 : scales[i];
    }
    check(std::isfinite(x), "Invalid model value");
    return x;
}

struct Models {
    std::string cards;
    double threshold, breakdown;
};

Models models(const SwitchingSweep& s) {
    check(s.mosfet.size() <= 8192 && s.driver.size() <= 8192, "Model exceeds 8192 bytes");
    const auto text = lower(s.mosfet);
    const auto open = text.find('('), close = text.rfind(')');
    check(open < close && close != std::string::npos && text.find_first_not_of(" \t\r\n", close+1) ==
          std::string::npos, "Supply a local MOSFET .model with parameters");
    std::istringstream header(text.substr(0, open));
    header.imbue(std::locale::classic());
    std::string card, id, type, extra;
    check((header >> card >> id >> type) && !(header >> extra) && card == ".model" && name(id) &&
          type == "vdmos", "Expected an N-channel VDMOS .model");
    std::istringstream body(text.substr(open+1, close-open-1));
    body.imbue(std::locale::classic());
    std::map<std::string, double> params;
    auto out = stream();
    out << ".model fet vdmos(";
    for (std::string token; body >> token;) {
        const auto eq = token.find('=');
        const auto key = token.substr(0, eq);
        check(eq != std::string::npos && name(key) && !params.contains(key) &&
              key != "pchan" && key != "nchan", "Invalid VDMOS parameter");
        params[key] = value(token.substr(eq+1));
        out << key << '=' << params[key] << ' ';
    }
    check(params["vto"] > 0 && params["kp"] > 0 && params["cgs"] > 0 &&
          (!params.contains("bv") || params.at("bv") > 0), "Check VTO, KP, CGS and BV in the MOSFET model");
    out << ")\n";

    std::istringstream driver(lower(s.driver));
    bool start = false, end = false, gain = false;
    for (std::string line; std::getline(driver, line);) {
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        if (!(row >> card) || card.starts_with('*')) continue;
        std::string a, b, p, q, v;
        check(!end, "Unexpected card after driver .ends");
        if (!start) {
            check(card == ".subckt" && (row >> id >> a >> b >> p) && !(row >> extra) &&
                  name(id) && name(a) && name(b) && name(p) && a != b && b != p && p != a,
                  "Expected a driver .subckt with three pins");
            out << ".subckt driver " << a << ' ' << b << ' ' << p << '\n';
            start = true;
        } else if (card == ".ends") {
            check(!(row >> extra) || (extra == id && !(row >> extra)), "Wrong driver .ends");
            end = true;
        } else {
            check(name(card) && (row >> a >> b) && name(a) && name(b), "Invalid driver element");
            out << card << ' ' << a << ' ' << b << ' ';
            if (card[0] == 'e') {
                check((row >> p >> q) && name(p) && name(q), "Invalid driver control");
                out << p << ' ' << q << ' ';
                gain = true;
            } else check(card[0] == 'r' || card[0] == 'c', "Unsupported driver element");
            check((row >> v) && !(row >> extra), "Invalid driver value");
            const double x = value(v);
            check(x > 0, "Driver values must be positive");
            out << x << '\n';
        }
    }
    check(end && gain, "Supply a complete local driver model with a voltage gain");
    return {out.str() + ".ends driver\n", params.at("vto"), params["bv"]};
}

constexpr double edge = 1e-9;
constexpr double start_s = 20e-9;

double stop(const SwitchingSweep& s) {
    return start_s + 2*s.dead_time_s + 2*s.on_time_s + 2*edge;
}

void validate(const Em3dModelRequest& field, const SwitchingSweep& s) {
    const auto positive = [](double x) { return x > 0 && std::isfinite(x); };
    check(positive(s.v_ds_max) && positive(s.f_sw_hz) && positive(s.load_a) && positive(s.coss_f),
          "Supply the rating, frequency, load and additional Coss");
    check(positive(s.on_time_s) && s.dead_time_s >= 0 && positive(s.step_s) && s.step_s <= edge/2 &&
          stop(s)*s.f_sw_hz <= 1 && stop(s)/s.step_s <= 100000, "Invalid pulse timing or step count");
    check(!s.settings.empty() && s.settings.size() <= 128, "Supply 1 to 128 gate settings");
    for (const auto& g : s.settings)
        check(positive(g.rg_on_ohm) && positive(g.rg_off_ohm) &&
              ((g.snubber_ohm == 0 && g.snubber_f == 0) || (positive(g.snubber_ohm) && positive(g.snubber_f))),
              "Invalid gate resistor or snubber");
    for (const auto& b : {s.bus_v, s.package_h, s.damping_ohm})
        check(b.low >= 0 && b.low <= b.high && std::isfinite(b.high), "Invalid sensitivity bounds");
    check(s.bus_v.low > 0 && s.damping_ohm.low > 0, "Bus and damping must be positive");
    check(s.package_h.high == 0 || (!field.device_includes_package.value_or(true) &&
          !field.field_includes_package.value_or(true)), "Package inductance already included or unknown");
    check(field.ports.size() == 2 || field.ports.size() == 3, "Expected loop and gate ports");
    std::set<std::string> pins;
    for (const auto& port : field.ports)
        check(pins.insert(port.signal).second && pins.insert(port.return_node).second,
              "Use separate terminals for the loop and each gate");
}

std::string deck(const SwitchingSweep& s, const Models& m, const Em3dMacromodel& board,
                 const GateSetting& g, const StressCorner& c, bool low_gate) {
    auto out = stream();
    out << "* HyperRoute switching stress\n.option reltol=1e-5 method=gear filetype=ascii temp=27\n"
        << board.subckt << m.cards
        << "Vbus bus 0 " << c.bus_v << "\nIload sw 0 " << s.load_a
        << "\nXboard bus " << (c.package_h ? "pkg" : "d") << " rg gh "
        << (low_gate ? "rl gl " : "") << "em3d\n";
    if (c.package_h) out << "Lpkg pkg d " << c.package_h << '\n';
    out << "Mh d gh sw fet\nMl sw gl 0 fet\nEds ds 0 d sw 1\n"
        << "Ch d chx " << s.coss_f << "\nRh chx sw " << c.damping_ohm
        << "\nCl sw clx " << s.coss_f << "\nRl clx 0 " << c.damping_ohm << '\n';
    if (g.snubber_f) out << "Rsn sw sn " << g.snubber_ohm << "\nCsn sn 0 " << g.snubber_f << '\n';
    out << "Vh h sw pulse(0 1 " << start_s+s.dead_time_s << " 1n 1n " << s.on_time_s
        << ' ' << 2*stop(s) << ")\nVl l 0 pulse(1 0 " << start_s << " 1n 1n "
        << s.on_time_s+2*s.dead_time_s << ' ' << 2*stop(s) << ")\n"
        << "Xhigh h oh sw driver\nXlow l ol 0 driver\n"
        << "Rgh oh rg R={v(h,sw)>.5 ? " << g.rg_on_ohm << " : " << g.rg_off_ohm << "}\n"
        << "Rgl ol " << (low_gate ? "rl" : "gl") << " R={v(l)>.5 ? " << g.rg_on_ohm
        << " : " << g.rg_off_ohm << "}\n"
        << ".save v(ds) v(sw) @mh[vgs] @ml[vgs] @mh[id] @ml[id]\n"
        << ".tran " << s.step_s << ' ' << stop(s) << " 0 " << s.step_s << "\n.end\n";
    return out.str();
}

struct Workspace {
    fs::path dir;
    Workspace() {
        std::random_device random;
        dir = fs::temp_directory_path() / ("kr-spice-" + std::to_string(random()) + "-" + std::to_string(random()));
#ifdef _WIN32
        check(fs::create_directory(dir), "Cannot create the ngspice directory");
#else
        check(::mkdir(dir.c_str(), 0700) == 0, "Cannot create the ngspice directory");
#endif
    }
    ~Workspace() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

bool launch(const fs::path& dir) {
    const char* missing = "Cannot start ngspice. Check PATH.";
#ifdef _WIN32
    std::wstring path(32768, L'\0'), program(32768, L'\0');
    const DWORD length = GetEnvironmentVariableW(L"PATH", path.data(), static_cast<DWORD>(path.size()));
    check(length && length < path.size(), missing);
    DWORD n = SearchPathW(path.c_str(), L"ngspice_con.exe", nullptr, static_cast<DWORD>(program.size()), program.data(), nullptr);
    if (!n) n = SearchPathW(path.c_str(), L"ngspice.exe", nullptr, static_cast<DWORD>(program.size()), program.data(), nullptr);
    check(n && n < program.size(), missing);
    // The Windows build uses argv[0] to find its installation's spinit.
    program.resize(n);
    std::wstring args = L"\"" + program + L"\" -n -b -o log -r raw deck";
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION child{};
    check(CreateProcessW(program.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                         nullptr, dir.c_str(), &start, &child) != 0, missing);
    CloseHandle(child.hThread);
    DWORD code = 1;
    WaitForSingleObject(child.hProcess, INFINITE);
    const bool ok = GetExitCodeProcess(child.hProcess, &code) && code == 0;
    CloseHandle(child.hProcess);
    return ok;
#else
    std::array<std::string, 8> args{"ngspice", "-n", "-b", "-o", (dir/"log").string(),
                                    "-r", (dir/"raw").string(), (dir/"deck").string()};
    std::array<char*, 9> argv{};
    for (std::size_t i = 0; i < args.size(); ++i) argv[i] = args[i].data();
    pid_t pid{};
    posix_spawn_file_actions_t actions;
    check(posix_spawn_file_actions_init(&actions) == 0, missing);
    const bool started = posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) == 0 &&
                         posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO) == 0 &&
                         posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ) == 0;
    posix_spawn_file_actions_destroy(&actions);
    check(started, missing);
    int status{};
    while (waitpid(pid, &status, 0) < 0) check(errno == EINTR, "Cannot wait for ngspice");
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
#endif
}

// Keep the adaptive time grid. A fixed output grid can hide a short peak.
struct Traces {
    std::vector<double> time, high_v, low_v, high_gate, low_gate, high_a, low_a;
};

Traces transient(const std::string& circuit, double stop_s) {
    Workspace temp;
    std::ofstream input(temp.dir/"deck");
    input << circuit;
    input.close();
    check(input.good(), "Cannot write switching deck");
    const bool ok = launch(temp.dir);
    std::ifstream log(temp.dir/"log");
    std::ostringstream bytes;
    bytes << log.rdbuf();
    const auto messages = lower(bytes.str());
    if (!ok || messages.empty() || messages.find("warning") != std::string::npos ||
        messages.find("error") != std::string::npos || messages.find("aborted") != std::string::npos ||
        messages.find("failed") != std::string::npos)
        throw std::runtime_error("ngspice rejected the switching deck\n" + bytes.str());

    std::ifstream raw(temp.dir/"raw");
    raw.imbue(std::locale::classic());
    std::size_t cols = 0, rows = 0;
    bool tran = false;
    for (std::string line; std::getline(raw, line);) {
        if (line.starts_with("Plotname: Transient Analysis")) tran = true;
        if (line.starts_with("No. Variables:")) cols = std::stoul(line.substr(14));
        if (line.starts_with("No. Points:")) rows = std::stoul(line.substr(11));
        if (line.starts_with("Variables:")) break;
    }
    Traces t;
    std::map<std::string, std::vector<double>*> probes{
        {"time", &t.time}, {"v(ds)", &t.high_v}, {"v(sw)", &t.low_v},
        {"v(@mh[vgs])", &t.high_gate}, {"v(@ml[vgs])", &t.low_gate},
        {"i(@mh[id])", &t.high_a}, {"i(@ml[id])", &t.low_a}};
    std::array<std::vector<double>*, 7> order{};
    check(tran && cols == order.size() && rows >= 3 && rows <= 500000, "Invalid switching plot");
    std::string label, unit;
    std::size_t index = 0;
    for (std::size_t i = 0; i < order.size(); ++i) {
        check((raw >> index >> label >> unit) && index == i && probes.contains(label), "Invalid switching probe");
        order[i] = probes.at(label);
        probes.erase(label);
    }
    check((raw >> label) && label == "Values:", "Missing switching samples");
    for (std::size_t i = 0; i < rows; ++i) {
        check((raw >> index) && index == i, "Missing switching row");
        for (auto* values : order) {
            double sample = 0;
            check((raw >> sample) && std::isfinite(sample), "Invalid switching sample");
            values->push_back(canonical(sample));
        }
    }
    check(t.time.front() == 0 && std::abs(t.time.back()-stop_s) < 1e-8*stop_s && !(raw >> label),
          "Incomplete switching transient");
    return t;
}

// Use two successive maxima on the same device, above the bus by at least
// 1%. A single spike gives no period. Do not count the next commanded edge.
std::optional<double> ringing(const Traces& t, const std::vector<double>& v, std::size_t peak,
                              double bus, double end) {
    for (std::size_t i = peak+2; i+1 < v.size() && t.time[i] < end; ++i)
        if (v[i] > bus*1.01 && v[i-1] < v[i] && v[i] >= v[i+1])
            return 1/(t.time[i]-t.time[peak]);
    return {};
}

void measure(const SwitchingSweep& s, const Models& m, const Traces& t, StressCorner& c) {
    const auto high = std::max_element(t.high_v.begin(), t.high_v.end());
    const auto low = std::max_element(t.low_v.begin(), t.low_v.end());
    c.v_ds_peak = std::max(*high, *low);
    c.margin_v = s.v_ds_max - c.v_ds_peak;
    // BV is the model's reverse knee at IBV. Do not infer it from the
    // datasheet rating. Include the last 1% below BV as possible clamping.
    c.clamped = m.breakdown > 0 && c.v_ds_peak >= 0.99*m.breakdown;
    const bool high_side = *high > *low;
    const auto& v = high_side ? t.high_v : t.low_v;
    const auto peak = static_cast<std::size_t>(high_side ? high-t.high_v.begin() : low-t.low_v.begin());
    const double off = start_s + s.dead_time_s + edge + s.on_time_s;
    c.ringing_hz = ringing(t, v, peak, c.bus_v, t.time[peak] < off ? off : stop(s));

    const SpiceWaveform h(t.time, t.high_gate), l(t.time, t.low_gate);
    const auto up = h.crossing(m.threshold, SpiceEdge::rise);
    const auto down = h.crossing(m.threshold, SpiceEdge::fall);
    const auto release = l.crossing(m.threshold, SpiceEdge::fall);
    const auto engage = l.crossing(m.threshold, SpiceEdge::rise);
    check(up && down && release && engage && *up < off && *down >= off && *release < off && *engage >= off &&
          t.low_gate.front() > m.threshold && t.high_gate.front() < m.threshold &&
          t.low_gate.back() > m.threshold && t.high_gate.back() < m.threshold &&
          *std::min_element(t.high_v.begin(), t.high_v.end()) < c.bus_v/2 &&
          *std::min_element(t.low_v.begin(), t.low_v.end()) < c.bus_v/2 &&
          *low > c.bus_v/2, "Incomplete half-bridge commutation");
    c.dead_time_margin_s = std::min(*up-*release, *engage-*down);

    // Integrate channel overlap power on both edges. Exclude steady on-state
    // conduction below 1% of the bus, off-state displacement and diode loss.
    const auto power = [&](double volts, double gate, double amps) {
        return gate > m.threshold && volts > 0.01*c.bus_v ? volts*std::max(0., amps) : 0.;
    };
    double joules = 0, previous = 0;
    for (std::size_t i = 0; i < t.time.size(); ++i) {
        const double watts = power(t.high_v[i], t.high_gate[i], t.high_a[i])
                           + power(t.low_v[i], t.low_gate[i], t.low_a[i]);
        if (i) joules += (previous+watts)*0.5*(t.time[i]-t.time[i-1]);
        previous = watts;
        // A second gate excursion can invalidate an otherwise good first gap.
        if (t.high_gate[i] > m.threshold && t.low_gate[i] > m.threshold)
            c.dead_time_margin_s = std::min(c.dead_time_margin_s, 0.);
    }
    c.switching_loss_w = joules*s.f_sw_hz;
    check(std::isfinite(c.switching_loss_w) && (!c.ringing_hz || std::isfinite(*c.ringing_hz)),
          "Invalid switching metric");
}

bool clamped(const StressPoint& p) {
    return std::any_of(p.corners.begin(), p.corners.end(), [](const auto& c) { return c.clamped; });
}

void summarize(StressPoint& p) {
    p.verdict = switching_stress_verdict(p.corners);
    const auto& first = p.corners.front();
    p.peak_v = {first.v_ds_peak, first.v_ds_peak};
    p.loss_w = {first.switching_loss_w, first.switching_loss_w};
    for (const auto& c : p.corners) {
        p.peak_v.low = std::min(p.peak_v.low, c.v_ds_peak);
        p.peak_v.high = std::max(p.peak_v.high, c.v_ds_peak);
        p.loss_w.low = std::min(p.loss_w.low, c.switching_loss_w);
        p.loss_w.high = std::max(p.loss_w.high, c.switching_loss_w);
    }
}

void report(SwitchingReport& out, const SwitchingSweep& s, const Models& m) {
    double max_v = s.v_ds_max, max_w = 0;
    for (auto& p : out.points) {
        max_v = std::max(max_v, p.peak_v.high);
        max_w = std::max(max_w, p.loss_w.high);
        p.pareto = !clamped(p) && std::none_of(out.points.begin(), out.points.end(), [&](const auto& q) {
            return !clamped(q) && q.loss_w.high <= p.loss_w.high && q.peak_v.high <= p.peak_v.high &&
                   (q.loss_w.high < p.loss_w.high || q.peak_v.high < p.peak_v.high);
        });
    }
    const auto x = [&](double watts) { return 64 + (max_w ? watts/max_w*520 : 0); };
    const auto y = [&](double volts) { return 264 - volts/max_v*230; };
    auto json = stream(), html = stream();
    json << std::boolalpha << "{\"schema\":\"kr.switching_stress\",\"schema_version\":1,\"v_ds_max\":"
         << s.v_ds_max << ",\"f_sw_hz\":" << s.f_sw_hz << ",\"load_a\":" << s.load_a
         << ",\"coss_f\":" << s.coss_f << ",\"dead_time_s\":" << canonical(s.dead_time_s)
         << ",\"on_time_s\":" << s.on_time_s << ",\"step_s\":" << s.step_s
         << ",\"breakdown_v\":";
    if (m.breakdown) json << m.breakdown;
    else json << "null";
    json << ",\"points\":[";
    html << std::setprecision(6)
         << "<!doctype html><meta charset=\"utf-8\"><title>Switching stress</title>"
         << "<h1>Switching stress at " << s.f_sw_hz << " Hz</h1>"
         << "<p>Measure unresolved cases on the bench. A clamp can hide the true peak.</p>"
         << "<p>Lines show corner ranges. Dots show worst values. Green marks the Pareto front. "
         << "Red marks a clamp. The dashed line is the " << s.v_ds_max << " V rating.</p>"
         << "<svg viewBox=\"0 0 660 320\" width=\"660\" role=\"img\" aria-label=\"Peak Vds versus switching loss\">"
         << "<path d=\"M64 34V264H584\" fill=\"none\" stroke=\"black\"/>"
         << "<path d=\"M64 " << y(s.v_ds_max) << "h520\" stroke=\"red\" stroke-dasharray=\"5 4\"/>"
         << "<text x=\"64\" y=\"22\">Peak Vds (V)</text><text x=\"8\" y=\"40\">" << max_v
         << "</text><text x=\"44\" y=\"279\">0</text><text x=\"560\" y=\"286\">" << max_w
         << "</text><text x=\"230\" y=\"304\">Switching loss (W)</text>";
    auto rows = stream();
    rows << std::setprecision(6);
    for (std::size_t i = 0; i < out.points.size(); ++i) {
        const auto& p = out.points[i];
        const auto& g = p.gate;
        json << (i ? "," : "") << "\n{\"rg_on_ohm\":" << g.rg_on_ohm << ",\"rg_off_ohm\":" << g.rg_off_ohm
             << ",\"snubber_ohm\":" << g.snubber_ohm << ",\"snubber_f\":" << g.snubber_f
             << ",\"verdict\":\"" << p.verdict << "\",\"bench_required\":" << (p.verdict == "unresolved")
             << ",\"pareto\":" << p.pareto << ",\"clamped\":" << clamped(p)
             << ",\"peak_v\":[" << p.peak_v.low << ',' << p.peak_v.high
             << "],\"loss_w\":[" << p.loss_w.low << ',' << p.loss_w.high << "],\"corners\":[";
        const auto color = clamped(p) ? "red" : p.pareto ? "green" : "gray";
        html << "<g><title>Setting " << i+1 << ", " << p.verdict << "</title><path d=\"M" << x(p.loss_w.low)
             << ' ' << y(p.peak_v.high) << 'H' << x(p.loss_w.high) << 'V' << y(p.peak_v.low)
             << "\" fill=\"none\" stroke=\"" << color << "\"/><circle cx=\"" << x(p.loss_w.high)
             << "\" cy=\"" << y(p.peak_v.high) << "\" r=\"4\" fill=\"" << color << "\"/></g>";
        rows << "<h2>Setting " << i+1 << " &mdash; " << p.verdict << "</h2><p>Rg on/off "
             << g.rg_on_ohm << " / " << g.rg_off_ohm << " ohm. Snubber " << g.snubber_ohm << " ohm, "
             << g.snubber_f << " F. Peak " << p.peak_v.low << " to " << p.peak_v.high
             << " V. Loss " << p.loss_w.low << " to " << p.loss_w.high << " W.</p>"
             << "<table><tr><th>Damping (ohm)<th>Package (H)<th>Bus (V)<th>Peak (V)<th>Margin (V)"
             << "<th>Ringing (Hz)<th>Dead time (s)<th>Loss (W)<th>Clamped</tr>";
        for (const auto& c : p.corners) {
            json << (&c == &p.corners.front() ? "" : ",") << "{\"damping_ohm\":" << c.damping_ohm
                 << ",\"package_h\":" << c.package_h << ",\"bus_v\":" << c.bus_v
                 << ",\"v_ds_peak\":" << c.v_ds_peak << ",\"margin_v\":" << c.margin_v
                 << ",\"dead_time_margin_s\":" << c.dead_time_margin_s << ",\"switching_loss_w\":"
                 << c.switching_loss_w << ",\"clamped\":" << c.clamped << ",\"ringing_hz\":";
            rows << "<tr><td>" << c.damping_ohm << "<td>" << c.package_h << "<td>" << c.bus_v
                 << "<td>" << c.v_ds_peak << "<td>" << c.margin_v << "<td>";
            if (c.ringing_hz) {
                json << *c.ringing_hz;
                rows << *c.ringing_hz;
            } else {
                json << "null";
                rows << "unknown";
            }
            json << '}';
            rows << "<td>" << c.dead_time_margin_s << "<td>" << c.switching_loss_w << "<td>"
                 << (c.clamped ? "yes" : "no") << "</tr>";
        }
        rows << "</table>";
        json << "]}";
    }
    out.json = json.str() + "]}\n";
    out.html = html.str() + "</svg>" + rows.str() + "\n";
}

}  // namespace

SwitchingReport sweep_switching_stress(std::string_view pcb, const Em3dCutout& cutout,
                                       const Em3dModelRequest& field, const SwitchingSweep& s) {
    validate(field, s);
    const auto m = models(s);
    const auto board = make_em3d_macromodel(pcb, cutout, field);
    if (board.verdict != "resolved") throw std::invalid_argument("Field model: " + board.diagnostic);

    SwitchingReport result;
    const auto endpoints = [](StressBounds b) { return std::set<double>{canonical(b.low), canonical(b.high)}; };
    const auto damping = endpoints(s.damping_ohm);
    const auto package = endpoints(s.package_h);
    const auto voltage = endpoints(s.bus_v);
    for (const auto& g : s.settings) {
        auto& p = result.points.emplace_back();
        p.gate = {g.rg_on_ohm, g.rg_off_ohm, canonical(g.snubber_ohm), canonical(g.snubber_f)};
        for (double r : damping)
            for (double l : package)
                for (double bus : voltage) {
                    auto& c = p.corners.emplace_back();
                    c.damping_ohm = r;
                    c.package_h = l;
                    c.bus_v = bus;
                    const auto circuit = deck(s, m, board, g, c, field.ports.size() == 3);
                    measure(s, m, transient(circuit, stop(s)), c);
                }
        summarize(p);
    }
    report(result, s, m);
    return result;
}

}  // namespace kr
