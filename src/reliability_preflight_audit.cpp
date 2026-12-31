// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/reliability_preflight_audit.hpp"
#include "rule_json.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <locale>
#include <numbers>
#include <random>
#include <set>
#include <sstream>
#include <thread>
#include <tuple>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace kr::reliability_preflight {
namespace {
namespace fs = std::filesystem;
using std::string;

bool positive(double x) { return std::isfinite(x) && x > 0; }
bool nonnegative(double x) { return std::isfinite(x) && x >= 0; }

void require_value(string& errors, Parameter value, const string& key, bool allow_zero = false) {
    if (value && (allow_zero ? nonnegative(*value) : positive(*value))) return;
    if (!errors.empty()) errors += ", ";
    errors += (value ? "invalid " : "missing ") + key;
}

Finding finding(string audit, string subject, string reason = {}, Verdict verdict = Verdict::Unassessed) {
    return {std::move(audit), std::move(subject), verdict, std::move(reason), {}, {}};
}

bool finite_metrics(const Finding& f) {
    return std::all_of(f.measurements.begin(), f.measurements.end(),
                       [](const auto& m) { return std::isfinite(m.second); });
}

std::ostringstream stream() {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(17);
    return os;
}
}  // namespace

Finding audit_crystal(const Crystal& c) {
    auto f = finding("crystal", c.reference);
    auto& error = f.reason;
    require_value(error, c.f0_hz, "f0_hz");
    require_value(error, c.esr_ohm, "esr_ohm");
    require_value(error, c.c0_pf, "c0_pf");
    require_value(error, c.cl_target_pf, "cl_target_pf");
    require_value(error, c.c1_pf, "c1_pf");
    require_value(error, c.c2_pf, "c2_pf");
    require_value(error, c.c_stray_pf, "c_stray_pf", true);
    if (c.gm_ms) require_value(error, c.gm_ms, "gm_ms");
    else if (c.r_neg_ohm) require_value(error, std::abs(*c.r_neg_ohm), "r_neg_ohm");
    else require_value(error, {}, "gm_ms or r_neg_ohm");
    require_value(error, c.min_safety_factor, "min_safety_factor");
    require_value(error, c.cl_tolerance_pct, "cl_tolerance_pct", true);
    if (c.drive_level_max_uw) require_value(error, c.drive_level_max_uw, "drive_level_max_uw");
    if (c.i_drive_rms_a) require_value(error, c.i_drive_rms_a, "i_drive_rms_a", true);
    if (c.v_osc_rms) require_value(error, c.v_osc_rms, "v_osc_rms", true);
    if (!error.empty()) return f;

    const double cl = *c.c1_pf * *c.c2_pf / (*c.c1_pf + *c.c2_pf) + *c.c_stray_pf;
    const double mismatch = 100 * (cl - *c.cl_target_pf) / *c.cl_target_pf;
    const double wc = 2 * std::numbers::pi * *c.f0_hz * (*c.c0_pf + cl) * 1e-12;
    const double gm = 4000 * *c.esr_ohm * wc * wc;  // mS
    const double ratio = 1 + *c.c0_pf / cl;
    const double r = *c.esr_ohm * ratio * ratio;
    const double margin = c.gm_ms ? *c.gm_ms / gm : std::abs(*c.r_neg_ohm) / r;
    f.measurements = {{"cl_actual_pf", cl}, {"cl_error_pct", mismatch}, {"gm_crit_ms", gm},
                      {"r_crit_ohm", r}, {"safety_factor", margin}, {"min_safety_factor", c.min_safety_factor}};
    f.details["basis"] = c.gm_ms ? "gm_ms" : "r_neg_ohm";
    bool overdrive = false;
    if (c.i_drive_rms_a || c.v_osc_rms) {
        // Estimate motional current from RMS voltage across the crystal at load resonance.
        const double current = c.i_drive_rms_a ? *c.i_drive_rms_a : wc * *c.v_osc_rms;
        const double power = current * current * *c.esr_ohm * 1e6;
        f.measurements["drive_uw"] = power;
        if (c.drive_level_max_uw) {
            f.measurements["drive_ratio"] = power / *c.drive_level_max_uw;
            overdrive = power > *c.drive_level_max_uw;
        }
    }
    if (!finite_metrics(f) || !positive(cl)) return finding("crystal", c.reference, "calculation out of range");
    if (margin < c.min_safety_factor || overdrive) {
        f.verdict = Verdict::Fail;
        if (margin < c.min_safety_factor) error = "insufficient startup margin";
        if (overdrive) error += error.empty() ? "drive limit exceeded" : ", drive limit exceeded";
    } else if (c.drive_level_max_uw && !c.i_drive_rms_a && !c.v_osc_rms) {
        error = "missing i_drive_rms_a or v_osc_rms";
    } else if (std::abs(mismatch) > c.cl_tolerance_pct) {
        f.verdict = Verdict::Warn;
        error = "load capacitance outside tolerance";
    } else {
        f.verdict = Verdict::Pass;
    }
    return f;
}

namespace {
using Index = std::map<string, std::size_t>;
using Matrix = std::vector<std::vector<double>>;

// The source is the last node and has zero drop. Solve the reduced augmented
// system in mOhm, A and mV. First maximum wins ties in the pivot search.
bool solve(Matrix& a, std::vector<double>& drop) {
    const auto n = a.size();
    for (std::size_t k = 0; k < n; ++k) {
        auto pivot = k;
        for (auto i = k + 1; i < n; ++i)
            if (std::abs(a[i][k]) > std::abs(a[pivot][k])) pivot = i;
        std::swap(a[k], a[pivot]);
        if (!positive(std::abs(a[k][k]))) return false;
        for (auto i = k + 1; i < n; ++i) {
            const double scale = a[i][k] / a[k][k];
            for (auto j = k + 1; j <= n; ++j) a[i][j] -= scale * a[k][j];
        }
    }
    for (auto i = n; i-- > 0;) {
        double b = a[i][n];
        for (auto j = i + 1; j < n; ++j) b -= a[i][j] * drop[j];
        drop[i] = b / a[i][i];
    }
    return true;
}

Parameter capacity(const Contact& c, double ambient) {
    const auto& curve = c.derating;
    if (curve.empty()) return c.i_rated_a;
    double factor = curve.front().factor;
    for (std::size_t i = 0; i < curve.size(); ++i) {
        const auto [temp, scale] = curve[i];
        if (!std::isfinite(temp) || !nonnegative(scale) || scale > 1) return {};
        if (i == 0) continue;
        const auto [prev, start] = curve[i - 1];
        if (temp <= prev) return {};
        if (ambient >= prev) factor = std::lerp(start, scale, std::min(1., (ambient - prev) / (temp - prev)));
    }
    return *c.i_rated_a * factor;
}

struct Load {
    double incoming = 0, onward = 0, power = 0, utilization = -1;
    string limiting;
    std::size_t upstream = 0;
    void add(double amps, double mw, double pct, const string& path, std::size_t from = 0) {
        incoming += amps;
        power += mw;
        if (pct > utilization) {
            utilization = pct;
            limiting = path;
            upstream = from;
        }
    }
    void report(Finding& row, double drop) const {
        row.measurements = {{"current_a", incoming}, {"drop_mv", drop}, {"power_mw", power},
                            {"utilization_pct", utilization}};
        row.details["limiting_contact"] = limiting;
        row.verdict = utilization > 100 ? Verdict::Fail : Verdict::Pass;
        if (row.verdict == Verdict::Fail) row.reason = "contact ampacity exceeded";
    }
};

string link_name(const Connector& c) { return c.from + "/" + c.reference + "/" + c.to; }

// Solve rail drop magnitudes with the same current demand on both rails.
// Conventional current on the return rail goes from the load back to the source.
Findings rail_rows(const Network& net, const Index& ids, Rail rail) {
    const string side = rail == Rail::Supply ? "supply" : "return";
    const auto n = ids.size() - 1;
    Matrix a(n, std::vector<double>(n + 1));
    double demand = 0;
    for (const auto& b : net.instances) {
        demand += b.local_a + b.downstream_a;
        if (b.instance_id != net.source_id) a[ids.at(b.instance_id)][n] = b.local_a + b.downstream_a;
    }
    std::vector<std::vector<std::size_t>> adj(n + 1);
    for (const auto& c : net.connectors) {
        const auto u = ids.at(c.from), v = ids.at(c.to);
        for (const auto& p : c.contacts) {
            if (p.rail != rail) continue;
            const double g = 1 / (*p.r_contact_mohm + p.r_wire_mohm);
            for (const auto& [i, j] : {std::pair{u, v}, std::pair{v, u}}) {
                adj[i].push_back(j);
                if (i == n) continue;
                a[i][i] += g;
                if (j != n) a[i][j] -= g;
            }
        }
    }
    // At exactly zero drop, orient idle branches in breadth-first order.
    // Every unloaded node then still has an acyclic path to the source.
    std::vector<std::size_t> order(n + 1, n + 1);
    order[n] = 0;
    std::vector<std::size_t> queue{n};
    for (std::size_t k = 0; k < queue.size(); ++k)
        for (auto next : adj[queue[k]])
            if (order[next] == n + 1) {
                order[next] = queue.size();
                queue.push_back(next);
            }
    for (const auto& [id, i] : ids)
        if (order[i] == n + 1) return {finding("network", id, "open " + side + " path to " + net.source_id, Verdict::Fail)};

    std::vector<double> drop(n + 1);
    if (!solve(a, drop)) return {finding("network", side, "singular conductance matrix")};
    Findings rows;
    std::vector<Load> loads(n + 1);
    for (const auto& c : net.connectors) {
        auto u = ids.at(c.from), v = ids.at(c.to);
        if (std::tie(drop[u], order[u]) > std::tie(drop[v], order[v])) std::swap(u, v);
        const double mv = drop[v] - drop[u];
        Load total;
        const auto link = link_name(c);
        for (const auto& p : c.contacts) {
            if (p.rail != rail) continue;
            const double amps = mv / (*p.r_contact_mohm + p.r_wire_mohm);
            const double rating = *capacity(p, net.ambient_c);
            const double pct = 100 * amps / rating;
            const auto path = link + "/" + p.pin;
            const double power = amps * mv;
            auto row = finding("contact", path);
            Load single;
            single.add(amps, power, pct, path);
            single.report(row, mv);
            row.details["rail"] = side;
            row.details["current_from"] = (rail == Rail::Supply) == (u == ids.at(c.from)) ? c.from : c.to;
            row.measurements["rating_a"] = rating;
            row.measurements["contact_drop_mv"] = amps * *p.r_contact_mohm;
            row.measurements["contact_power_mw"] = amps * amps * *p.r_contact_mohm;
            rows.push_back(std::move(row));
            total.add(amps, power, pct, path);
            loads[u].onward += amps;
            loads[v].add(amps, power, pct, path, u);
            if (u == n) loads[n].add(0, power, pct, path, n);
        }
        if (total.utilization < 0) continue;
        auto row = finding("connector", link);
        row.details["rail"] = side;
        total.report(row, mv);
        rows.push_back(std::move(row));
    }
    for (const auto& b : net.instances) {
        const auto i = ids.at(b.instance_id);
        // The ideal source also supplies any sinks declared on its own board.
        if (i == n) loads[n].incoming = demand;
        const auto& load = loads[i];
        const double residual = load.incoming - load.onward - b.local_a - b.downstream_a;
        if (!std::isfinite(residual) || std::abs(residual) > 1e-6 || load.utilization < 0)
            return {finding("network", b.instance_id, side + " node balance unresolved")};
        auto row = finding("instance", b.instance_id);
        load.report(row, drop[i]);
        row.details["rail"] = side;
        row.details["board_ref"] = b.board_ref;
        // Follow the most utilized incoming contact at each hop. In a mesh
        // this is a witness, not an assertion that all current took that path.
        string witness;
        for (auto j = i; j != n; j = loads[j].upstream) {
            if (loads[j].utilization < 0)
                return {finding("network", b.instance_id, side + " path unresolved")};
            if (!witness.empty()) witness += " <- ";
            witness += loads[j].limiting;
        }
        row.details["path_to_source"] = i == n ? net.source_id : witness;
        row.measurements["kcl_error_a"] = residual;
        row.measurements["local_a"] = b.local_a;
        row.measurements["onward_a"] = load.onward + b.downstream_a;
        rows.push_back(std::move(row));
    }
    for (const auto& row : rows)
        if (!finite_metrics(row)) return {finding("network", side, "calculation out of range")};
    return rows;
}

void append(Findings& out, Findings more) {
    out.insert(out.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
}
}  // namespace

Findings audit_network(const Network& net) {
    if (net.instances.size() < 2 || net.instances.size() > 2048 || !std::isfinite(net.ambient_c))
        return {finding("network", net.source_id, "expected 2 to 2048 instances and finite ambient_c")};
    Index ids;
    std::size_t next = 0;
    for (const auto& b : net.instances) {
        const auto index = b.instance_id == net.source_id ? net.instances.size() - 1 : next++;
        if (b.instance_id.empty() || !ids.emplace(b.instance_id, index).second ||
            !nonnegative(b.local_a) || !nonnegative(b.downstream_a))
            return {finding("network", b.instance_id, "invalid instance ID or demand")};
    }
    if (!ids.contains(net.source_id)) return {finding("network", net.source_id, "unknown source")};
    Findings errors;
    std::set<std::tuple<string, string, string, string>> pins;
    for (const auto& c : net.connectors) {
        if (!ids.contains(c.from) || !ids.contains(c.to) || c.from == c.to || c.contacts.empty())
            return {finding("network", link_name(c), "invalid endpoints or empty connector")};
        for (const auto& p : c.contacts) {
            const auto path = link_name(c) + "/" + p.pin;
            if (p.pin.empty() || !pins.emplace(c.from, c.to, c.reference, p.pin).second)
                errors.push_back(finding("contact", path, "missing or duplicate pin"));
            if (p.rail != p.mate_rail)
                errors.push_back(finding("contact", path, "reversed mate polarity", Verdict::Fail));
            string error;
            require_value(error, p.r_contact_mohm, "r_contact_mohm");
            require_value(error, p.i_rated_a, "i_rated_a");
            require_value(error, p.r_wire_mohm, "r_wire_mohm", true);
            if (error.empty() && !positive(capacity(p, net.ambient_c).value_or(0)))
                error = "invalid derating curve or zero derated ampacity";
            if (!error.empty()) errors.push_back(finding("contact", path, error));
        }
    }
    if (!errors.empty()) return errors;
    auto rows = rail_rows(net, ids, Rail::Supply);
    append(rows, rail_rows(net, ids, Rail::Return));
    return rows;
}

namespace {
struct Transient {
    string error, deck;
    double step_peak_v = 0;
};

Transient prepare(const HotplugCorner& c) {
    Transient t;
    require_value(t.error, c.v_bus_v, "v_bus_v");
    require_value(t.error, c.v_abs_max_v, "v_abs_max_v");
    require_value(t.error, c.l_cable_nh, "l_cable_nh");
    require_value(t.error, c.r_cable_mohm, "r_cable_mohm", true);
    require_value(t.error, c.c_mlcc_uf, "c_mlcc_uf");
    require_value(t.error, c.esr_mlcc_mohm, "esr_mlcc_mohm", true);
    require_value(t.error, c.t_plug_ns, "t_plug_ns");
    require_value(t.error, c.dc_bias_factor, "dc_bias_factor");
    if (c.dc_bias_factor > 1) t.error = "invalid dc_bias_factor";
    if (c.c_bulk_uf || c.esr_bulk_ohm) {
        require_value(t.error, c.c_bulk_uf, "c_bulk_uf");
        require_value(t.error, c.esr_bulk_ohm, "esr_bulk_ohm");
    }
    if (c.v_clamp_v || c.r_clamp_ohm) {
        require_value(t.error, c.v_clamp_v, "v_clamp_v");
        require_value(t.error, c.r_clamp_ohm, "r_clamp_ohm");
    }
    if (!t.error.empty()) return t;

    const double l = *c.l_cable_nh * 1e-9, cap = *c.c_mlcc_uf * c.dc_bias_factor * 1e-6;
    const double rc = *c.r_cable_mohm * 1e-3, esr = *c.esr_mlcc_mohm * 1e-3;
    const double zeta = (rc + esr) / 2 * std::sqrt(cap / l);
    const double excess = zeta < 1 ? std::exp(-std::numbers::pi * zeta / std::sqrt(1 - zeta*zeta)) : 0;
    t.step_peak_v = *c.v_bus_v * (1 + excess);
    const double rise = *c.t_plug_ns * 1e-9;
    const double total = cap + c.c_bulk_uf.value_or(0) * 1e-6;
    // Resolve the fast ceramic mode even with a much larger bulk capacitor.
    // PWL breakpoints force samples at the start and end of the source ramp.
    const double step = 2 * std::numbers::pi * std::sqrt(l * cap) / 512;
    const double stop = rise + 8 * 2 * std::numbers::pi * std::sqrt(l * total) + 10 * rc * total;
    if (!positive(step) || !positive(stop) || !positive(rise) || !positive(t.step_peak_v) || stop/step > 1e6) {
        t.error = "transient outside supported time range";
        return t;
    }
    auto out = stream();
    out << "Hot plug transient\n.options measdgt=12\nVplug src 0 PWL(0 0 " << rise << ' ' << *c.v_bus_v << ")\n";
    if (rc > 0) out << "Rcable src line " << rc << '\n';
    out << "Lcable " << (rc > 0 ? "line" : "src") << " bus " << l << '\n';
    if (esr > 0) out << "Resr bus ceramic " << esr << '\n';
    out << "Cmlcc " << (esr > 0 ? "ceramic" : "bus") << " 0 " << cap << '\n';
    if (c.c_bulk_uf)
        out << "Rbulk bus bulk " << *c.esr_bulk_ohm << "\nCbulk bulk 0 " << *c.c_bulk_uf * 1e-6 << '\n';
    if (c.v_clamp_v)
        out << "Bclamp bus 0 I=max(0,(V(bus)-" << *c.v_clamp_v << ")/" << *c.r_clamp_ohm << ")\n";
    out << ".tran " << step << ' ' << stop << " 0 " << step
        << "\n.measure tran peak_v MAX v(bus)\n.measure tran end_v FIND v(bus) AT=" << stop << "\n.end\n";
    t.deck = out.str();
    return t;
}

struct Workspace {
    fs::path dir;
    Workspace() {
        std::random_device random;
        dir = fs::temp_directory_path() / ("kr-plug-" + std::to_string(random()) + "-" + std::to_string(random()));
#ifdef _WIN32
        if (!fs::create_directory(dir))
#else
        if (::mkdir(dir.c_str(), 0700) != 0)
#endif
            throw std::runtime_error("cannot create simulation directory");
    }
    ~Workspace() {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }
};

enum class Run { Complete, Missing, Timeout, Failed };

Run launch(const fs::path& dir, const Simulator& sim) {
#ifdef _WIN32
    fs::path binary = sim.binary;
    if (binary.empty()) {
        std::wstring path(32768, L'\0'), exe(32768, L'\0');
        const DWORD len = GetEnvironmentVariableW(L"PATH", path.data(), static_cast<DWORD>(path.size()));
        if (!len || len >= path.size()) return Run::Missing;
        for (const auto name : {L"ngspice_con.exe", L"ngspice.exe"}) {
            DWORD size = SearchPathW(path.c_str(), name, nullptr, static_cast<DWORD>(exe.size()), exe.data(), nullptr);
            if (size && size < exe.size()) {
                binary = exe.substr(0, size);
                break;
            }
        }
    }
    if (binary.empty()) return Run::Missing;
    std::wstring args = L"\"" + binary.wstring() + L"\" -n -b -o log deck";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(binary.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, dir.c_str(), &startup, &child)) return Run::Missing;
    CloseHandle(child.hThread);
    const DWORD waited = WaitForSingleObject(child.hProcess, static_cast<DWORD>(sim.timeout.count()));
    DWORD code = 1;
    if (waited != WAIT_OBJECT_0) TerminateProcess(child.hProcess, 1);
    else GetExitCodeProcess(child.hProcess, &code);
    CloseHandle(child.hProcess);
    if (waited == WAIT_TIMEOUT) return Run::Timeout;
    return code == 0 ? Run::Complete : Run::Failed;
#else
    std::array<string, 6> args{sim.binary.empty() ? "ngspice" : sim.binary.string(), "-n", "-b", "-o",
                               (dir/"log").string(), (dir/"deck").string()};
    std::array<char*, 7> argv{};
    for (std::size_t i = 0; i < args.size(); ++i) argv[i] = args[i].data();
    pid_t child{};
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions)) return Run::Failed;
    const bool started = !posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) &&
                         !posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO) &&
                         !posix_spawnp(&child, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (!started) return Run::Missing;
    const auto deadline = std::chrono::steady_clock::now() + sim.timeout;
    int status{};
    while (true) {
        const auto result = waitpid(child, &status, WNOHANG);
        if (result == child) return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? Run::Complete : Run::Failed;
        if (result < 0 && errno != EINTR) return Run::Failed;
        if (std::chrono::steady_clock::now() >= deadline) {
            kill(child, SIGKILL);
            while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
            return Run::Timeout;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
#endif
}

Parameter measured_peak(const fs::path& log) {
    std::ifstream input(log);
    Parameter peak;
    bool complete = false;
    for (string line; std::getline(input, line);) {
        std::istringstream row(line);
        row.imbue(std::locale::classic());
        string key, equals;
        double value;
        if (!(row >> key >> equals >> value) || equals != "=" || !std::isfinite(value)) continue;
        if (key == "peak_v") peak = value;
        if (key == "end_v") complete = true;
    }
    return complete && peak && positive(*peak) ? peak : Parameter{};
}
}  // namespace

string build_hotplug_netlist(const HotplugCorner& corner) { return prepare(corner).deck; }

Finding audit_hotplug(const HotplugCorner& c, const Simulator& simulator) {
    const auto t = prepare(c);
    auto f = finding("hotplug", c.name, t.error);
    if (!t.error.empty()) return f;
    f.measurements = {{"rlc_step_peak_v", t.step_peak_v}, {"v_bus_v", *c.v_bus_v}, {"v_abs_max_v", *c.v_abs_max_v}};
    if (simulator.timeout.count() <= 0 || simulator.timeout > std::chrono::minutes(10)) {
        f.reason = "invalid simulator timeout";
        return f;
    }
    try {
        Workspace work;
        std::ofstream file(work.dir/"deck");
        file << t.deck;
        file.close();
        if (!file) throw std::runtime_error("cannot write deck");
        switch (launch(work.dir, simulator)) {
        case Run::Missing:
            f.verdict = Verdict::Unavailable;
            f.reason = "ngspice unavailable";
            return f;
        case Run::Timeout: f.reason = "ngspice timed out"; return f;
        case Run::Failed: f.reason = "ngspice failed"; return f;
        case Run::Complete: break;
        }
        const auto peak = measured_peak(work.dir/"log");
        if (!peak) {
            f.reason = "missing peak or incomplete transient";
            return f;
        }
        f.measurements["peak_v"] = *peak;
        f.measurements["overshoot_v"] = std::max(0., *peak - *c.v_bus_v);
        f.verdict = *peak > *c.v_abs_max_v ? Verdict::Fail : Verdict::Pass;
        if (f.verdict == Verdict::Fail) f.reason = "absolute maximum exceeded";
    } catch (const std::runtime_error&) {
        f.reason = "simulation workspace unavailable";
    }
    return f;
}

namespace {
struct Rule {
    string id, mpn, revision, package, stepping, pin, net, fact, mitigation, equals;
    Parameter minimum;
    Verdict mismatch = Verdict::Fail;
};

std::vector<Rule> read_rules(std::string_view json) {
    using namespace rule_json;
    const auto root = parse(json, {"schema_version", "rules"});
    std::vector<Rule> rules;
    for (const auto& obj : get(root, "rules", Kind::Array).arr_val) {
        fields(obj, {"id", "mpn", "silicon_revision", "package", "stepping", "pin", "net", "fact",
                     "mitigation", "equals", "minimum", "firmware", "severity"});
        const auto optional = [&](const string& k) { return obj.obj_val.contains(k) ? text(obj, k) : string{}; };
        Rule r;
        r.id = text(obj, "id");
        r.mpn = text(obj, "mpn");
        r.revision = text(obj, "silicon_revision");
        r.fact = text(obj, "fact");
        r.mitigation = text(obj, "mitigation");
        r.package = optional("package");
        r.stepping = optional("stepping");
        r.pin = optional("pin");
        r.net = optional("net");
        const auto severity = optional("severity");
        if (severity == "warn") r.mismatch = Verdict::Warn;
        else if (!severity.empty() && severity != "fail") throw std::invalid_argument("invalid severity");
        if (obj.obj_val.count("equals") + obj.obj_val.count("minimum") + obj.obj_val.count("firmware") != 1)
            throw std::invalid_argument("expected exactly one condition");
        if (obj.obj_val.contains("minimum")) r.minimum = get(obj, "minimum", Kind::Number).num_val;
        else if (obj.obj_val.contains("equals")) r.equals = text(obj, "equals");
        else {
            if (!get(obj, "firmware", Kind::Bool).bool_val || r.mismatch == Verdict::Warn)
                throw std::invalid_argument("firmware workaround must be mandatory");
            r.mismatch = Verdict::FirmwareWorkaroundRequired;
        }
        rules.push_back(std::move(r));
    }
    return rules;
}

Finding evaluate(const Rule& r, const Device& d) {
    auto f = finding("errata", d.refdes, "missing fact " + r.fact);
    f.details = {{"erratum_id", r.id}, {"mpn", d.mpn}, {"silicon_revision", d.silicon_revision},
                 {"package", d.package}, {"stepping", d.stepping}, {"pin", r.pin}, {"net", r.net},
                 {"fact", r.fact}, {"mitigation", r.mitigation}};
    if ((!r.package.empty() && d.package.empty()) || (!r.stepping.empty() && d.stepping.empty())) {
        f.reason = "missing package or stepping";
        return f;
    }
    bool satisfied;
    if (r.minimum) {
        f.measurements["minimum"] = *r.minimum;
        const auto it = d.values.find(r.fact);
        if (it == d.values.end() || !std::isfinite(it->second)) return f;
        f.measurements["actual"] = it->second;
        satisfied = it->second >= *r.minimum;
    } else if (!r.equals.empty()) {
        f.details["required"] = r.equals;
        const auto it = d.bindings.find(r.fact);
        if (it == d.bindings.end() || it->second.empty()) return f;
        f.details["actual"] = it->second;
        satisfied = it->second == r.equals;
    } else {
        const auto it = d.firmware.find(r.fact);
        if (it == d.firmware.end()) return f;
        satisfied = it->second;
        f.details["firmware"] = satisfied ? "enabled" : "disabled";
    }
    f.verdict = satisfied ? Verdict::Pass : r.mismatch;
    f.reason = satisfied ? "" : r.mitigation;
    return f;
}
}  // namespace

Findings audit_errata(std::string_view json, const std::vector<Device>& devices) {
    std::vector<Rule> rules;
    try {
        rules = read_rules(json);
    } catch (const std::invalid_argument& error) {
        return {finding("errata", "rules", error.what())};
    }
    if (devices.empty()) return {finding("errata", "devices", "missing device declarations")};
    Findings rows;
    for (const auto& d : devices) {
        const auto before = rows.size();
        for (const auto& r : rules) {
            if (r.mpn != d.mpn || r.revision != d.silicon_revision) continue;
            if (!r.package.empty() && !d.package.empty() && r.package != d.package) continue;
            if (!r.stepping.empty() && !d.stepping.empty() && r.stepping != d.stepping) continue;
            rows.push_back(evaluate(r, d));
        }
        if (before == rows.size()) {
            auto row = finding("errata", d.refdes, "no exact local rule for device and silicon_revision");
            row.details = {{"mpn", d.mpn}, {"silicon_revision", d.silicon_revision},
                           {"package", d.package}, {"stepping", d.stepping}};
            rows.push_back(std::move(row));
        }
    }
    return rows;
}

Findings audit_surface_leakage(const SurfaceCheck& check) {
    const auto& region = check.region;
    const auto& film = check.film;
    if (!positive(film.sheet_ohm.value_or(0)))
        return {finding("surface_leakage", region.layer, "Specify a positive sheet resistance in ohms.")};
    const auto report = solve_surface_flux(check.board.get(), region, check.circuit, film);
    if (report.unassessed)
        return {finding("surface_leakage", region.layer, "Check the geometry, circuit, film and mesh convergence.")};
    Findings rows;
    for (std::size_t i = 0; i < report.nodes.size(); ++i) {
        const auto& node = report.nodes[i];
        if (!node.high_impedance) continue;
        auto row = finding("surface_leakage", region.nets[i], "Check the leakage against the circuit limits.",
                           Verdict::Warn);
        row.details = {{"layer", region.layer}, {"basis", node.watch_crystal ? "watch_crystal" : "thevenin"}};
        row.measurements = {{"sheet_ohm", *film.sheet_ohm}, {"rh_percent", film.rh_percent},
                            {"thevenin_ohm", node.thevenin_ohm}, {"dry_v", node.dry_v}, {"wet_v", node.wet_v},
                            {"error_v", node.error_v}, {"leakage_into_node_a", node.leakage_into_node_a},
                            {"refinement_fraction", report.refinement_fraction}};
        rows.push_back(std::move(row));
    }
    if (rows.empty()) rows.push_back(finding("surface_leakage", region.layer, "No high impedance node.", Verdict::Pass));
    return rows;
}

Report audit(const Input& input, const Simulator& simulator) {
    Report report;
    auto& rows = report.findings;
    for (const auto& s : input.surfaces) append(rows, audit_surface_leakage(s));
    for (const auto& c : input.crystals) rows.push_back(audit_crystal(c));
    for (const auto& n : input.networks) append(rows, audit_network(n));
    for (const auto& c : input.corners) rows.push_back(audit_hotplug(c, simulator));
    if (!input.rules_json.empty() || !input.devices.empty()) append(rows, audit_errata(input.rules_json, input.devices));
    return report;
}

namespace {
string label(Verdict verdict) {
    switch (verdict) {
    case Verdict::Pass: return "pass";
    case Verdict::Warn: return "warn";
    case Verdict::Fail: return "fail";
    case Verdict::Unavailable: return "unavailable";
    case Verdict::FirmwareWorkaroundRequired: return "firmware_workaround_required";
    case Verdict::Unassessed: return "unassessed";
    }
    throw std::invalid_argument("invalid verdict");
}

struct Summary {
    int pass = 0, warn = 0, fail = 0, unassessed = 0;
    string overall;
    explicit Summary(const Report& report) {
        for (const auto& f : report.findings) {
            switch (f.verdict) {
            case Verdict::Pass: ++pass; break;
            case Verdict::Warn: ++warn; break;
            case Verdict::FirmwareWorkaroundRequired:
            case Verdict::Fail: ++fail; break;
            case Verdict::Unavailable:
            case Verdict::Unassessed: ++unassessed; break;
            }
        }
        overall = fail ? "fail" : unassessed || report.findings.empty() ? "unassessed" : warn ? "warn" : "pass";
    }
};

string quote(std::string_view s) {
    string result = "\"";
    constexpr char digits[] = "0123456789abcdef";
    for (unsigned char ch : s) {
        if (ch < 32) {
            result += "\\u00";
            result += digits[ch >> 4];
            result += digits[ch & 15];
        } else {
            if (ch == '"' || ch == '\\') result += '\\';
            result += static_cast<char>(ch);
        }
    }
    return result + '"';
}

string html(std::string_view s) {
    string out;
    for (char ch : s) {
        if (ch == '&') out += "&amp;";
        else if (ch == '<') out += "&lt;";
        else if (ch == '>') out += "&gt;";
        else out += ch;
    }
    return out;
}
}  // namespace

string to_json(const Report& report) {
    const Summary s(report);
    auto out = stream();
    out << "{\"schema_version\":" << Report::schema_version << ",\"overall\":" << quote(s.overall)
        << ",\"counts\":{\"pass\":" << s.pass << ",\"warn\":" << s.warn << ",\"fail\":" << s.fail
        << ",\"unassessed\":" << s.unassessed << "},\"findings\":[";
    bool first = true;
    for (const auto& f : report.findings) {
        if (!first) out << ',';
        first = false;
        out << "{\"audit\":" << quote(f.audit) << ",\"subject\":" << quote(f.subject)
            << ",\"verdict\":" << quote(label(f.verdict)) << ",\"reason\":" << quote(f.reason)
            << ",\"measurements\":{";
        string sep;
        for (const auto& [key, value] : f.measurements) {
            out << sep << quote(key) << ':';
            if (std::isfinite(value)) out << value;
            else out << "null";
            sep = ",";
        }
        out << "},\"details\":{";
        sep.clear();
        for (const auto& [key, value] : f.details) {
            out << sep << quote(key) << ':' << quote(value);
            sep = ",";
        }
        out << "}}";
    }
    out << "]}\n";
    return out.str();
}

string to_html(const Report& report) {
    const Summary s(report);
    auto out = stream();
    out << "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>Reliability preflight</title>"
           "<style>body{font:16px system-ui;margin:2em;color:#162433}table{border-collapse:collapse}"
           "th,td{padding:.6em;text-align:left;vertical-align:top;border-bottom:1px solid #bcc8d0}"
           "th{background:#e7eff6}td{overflow-wrap:anywhere}</style><h1>Reliability preflight</h1>"
           "<p>Schema " << Report::schema_version << " · Overall <b>" << s.overall << "</b> · "
        << s.pass << " pass · " << s.warn << " warn · " << s.fail << " fail · " << s.unassessed
        << " unassessed</p><table><thead><tr><th>Audit</th><th>Subject</th><th>Verdict</th>"
           "<th>Reason</th><th>Measurements</th><th>Details</th></tr></thead><tbody>";
    for (const auto& f : report.findings) {
        out << "<tr><td>" << html(f.audit) << "</td><td>" << html(f.subject) << "</td><td>"
            << label(f.verdict) << "</td><td>" << html(f.reason) << "</td><td>";
        for (const auto& [key, value] : f.measurements) out << html(key) << " = " << value << "<br>";
        out << "</td><td>";
        for (const auto& [key, value] : f.details) out << html(key) << " = " << html(value) << "<br>";
        out << "</td></tr>";
    }
    out << "</tbody></table></html>\n";
    return out.str();
}

}  // namespace kr::reliability_preflight
