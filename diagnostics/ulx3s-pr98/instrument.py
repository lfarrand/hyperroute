"""Install read-only trace hooks into an isolated, pinned C++ checkout."""
from pathlib import Path
import sys

src = Path(sys.argv[1]) / "src"


def insert(file, anchor, replacement):
    path = src / file
    original = path.read_text(encoding="utf-8")
    if original.count(anchor) != 1:
        raise RuntimeError(f"{file}: expected exactly one {anchor!r}")
    path.write_text(original.replace(anchor, replacement, 1), encoding="utf-8")


header = "    void phase(const std::string& next);"
insert("router_internal.hpp", header, header + """
    void trace_ulx_snapshot() const;
    void trace_ulx_order(const std::vector<int>& order) const;
    void trace_ulx_attempt(int net, const char* stage, int pass, bool kept,
                           int before_routed, long long before_budget) const;
""".rstrip())

insert("router.cpp", '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <cstdlib>\n#include <fstream>\n#include <iomanip>')

hooks = r'''
namespace {
bool trace_ulx_target(const std::string& net) {
    return net == "/usb/ANT_433MHz" || net == "WIFI_GPIO26" ||
           net == "FTDI_TXD" || net == "/flash/FLASH_MOSI" ||
           net == "USB_FTDI_D-" || net == "FTDI_nDTR";
}
}

void GridRouter::trace_ulx_order(const std::vector<int>& order) const {
    const char* log = std::getenv("KR_ULX_TRACE");
    if (!log) return;
    std::ofstream out(log, std::ios::app);
    for (int n : order) {
        const auto& net = b_.nets[n];
        out << "order\t" << n << '\t' << net.name << '\t' << plans_[n].hpwl;
        for (int p : net.pads)
            out << '\t' << b_.pads[p].ref << '-' << b_.pads[p].pin;
        out << '\n';
    }
}

void GridRouter::trace_ulx_attempt(int n, const char* stage, int pass, bool kept,
                                  int before_routed, long long before_budget) const {
    const char* log = std::getenv("KR_ULX_TRACE");
    if (!log || !trace_ulx_target(b_.nets[n].name)) return;
    std::ofstream out(log, std::ios::app);
    out << "attempt\t" << phase_open_.name << '\t' << b_.nets[n].name << '\t'
        << stage << '\t' << pass << '\t' << kept << '\t' << before_routed << '\t'
        << states_[n].routed << '\t' << before_budget << '\t' << extra_spent() << '\t'
        << extra_budget_ << '\n';
}

void GridRouter::trace_ulx_snapshot() const {
    const char* log = std::getenv("KR_ULX_TRACE");
    if (!log || states_.size() != b_.nets.size()) return;
    std::ofstream out(log, std::ios::app);
    out << std::setprecision(17);
    out << "phase\t" << phase_open_.name << '\t' << extra_spent() << '\t' << extra_budget_ << '\n';
    for (std::size_t n = 0; n < states_.size(); ++n) {
        const auto& st = states_[n];
        const auto& plan = plans_[n];
        const auto& net = b_.nets[n].name;
        if (trace_ulx_target(net))
            out << "state\t" << net << '\t' << st.routed << '\t' << st.connections
                << '\t' << static_cast<int>(st.fate) << '\n';
        const std::set<int> keep(st.junctions.begin(), st.junctions.end());
        for (const auto& c : st.conns) {
            std::vector<int> run;
            std::vector<uint8_t> narrow;
            auto flush = [&] {
                std::vector<RoutedWire> wires;
                if (run.size() >= 2) emit_wires(run, narrow, plan.w, w_def_, keep, wires);
                for (const auto& w : wires)
                    for (std::size_t k = 1; k < w.pts.size(); ++k)
                        out << "edge\t" << net << '\t' << w.layer << '\t' << w.width / 2
                            << '\t' << w.pts[k - 1].x << '\t' << w.pts[k - 1].y
                            << '\t' << w.pts[k].x << '\t' << w.pts[k].y << '\n';
                run.clear();
                narrow.clear();
            };
            for (std::size_t k = 0; k < c.nodes.size(); ++k) {
                const int node = c.nodes[k];
                if (!run.empty() && node_l(run.back()) != node_l(node)) {
                    flush();
                    const auto p = center(node_x(node), node_y(node));
                    if (plan.via >= 0)
                        out << "edge\t" << net << "\t-1\t" << b_.vias[plan.via].diameter / 2
                            << '\t' << p.x << '\t' << p.y << '\t' << p.x << '\t' << p.y << '\n';
                }
                run.push_back(node);
                narrow.push_back(c.narrow[k]);
            }
            flush();
        }
    }
    out << "endphase\n";
}

'''
insert("router.cpp", "void GridRouter::phase(const std::string& next) {", hooks + "void GridRouter::phase(const std::string& next) {")
insert("router.cpp", "        phases_.push_back(std::move(phase_open_));",
       "        trace_ulx_snapshot();\n        phases_.push_back(std::move(phase_open_));")
insert("router_negotiate.cpp", "    res.nets_to_route = static_cast<int>(order.size());",
       "    trace_ulx_order(order);\n    res.nets_to_route = static_cast<int>(order.size());")

insert("router_endgame.cpp", "        auto attempt = [&](auto&& build) {\n            build();",
       "        auto attempt = [&](auto&& build) {\n"
       "            const int before = states_[worst].routed;\n"
       "            const long long spent = extra_spent();\n"
       "            build();")
insert("router_endgame.cpp", "            if (!introduced_conflicts(worst, net_conflicts_)) return true;",
       "            const bool clean = !introduced_conflicts(worst, net_conflicts_);\n"
       "            trace_ulx_attempt(worst, \"settle\", guard, clean, before, spent);\n"
       "            if (clean) return true;")
insert("router_endgame.cpp", "        bool kept_now = false;",
       "        const int before = st.routed;\n"
       "        const long long spent = extra_spent();\n"
       "        bool kept_now = false;")
insert("router_endgame.cpp", "        if (kept_now) {",
       "        if (only_pass < 0) trace_ulx_attempt(n, \"second chance\", pass, kept_now, before, spent);\n"
       "        if (kept_now) {")
insert("router_repair.cpp", "        bool won = false;",
       "        const int before = states_[n].routed;\n"
       "        const long long spent = extra_spent();\n"
       "        bool won = false;")
insert("router_repair.cpp", "        if (won) {",
       "        trace_ulx_attempt(n, \"repair\", round, won, before, spent);\n"
       "        if (won) {")

decl = "    void trace_ulx_snapshot() const;"
insert("router_internal.hpp", decl, decl + "\n    void trace_ulx_blockers(int net, const std::vector<int>& blockers) const;")
open_phase = "void GridRouter::phase(const std::string& next) {"
insert("router.cpp", open_phase, r'''
void GridRouter::trace_ulx_blockers(int n, const std::vector<int>& blockers) const {
    const char* log = std::getenv("KR_ULX_TRACE");
    if (spec_master_ || !log || !trace_ulx_target(b_.nets[n].name)) return;
    std::ofstream out(log, std::ios::app);
    out << "blockers\t" << phase_open_.name << '\t' << b_.nets[n].name;
    for (int blocker : blockers) out << '\t' << b_.nets[blocker].name;
    out << '\n';
}

''' + open_phase)
line = "    bool ok = static_cast<int>(blockers.size()) <= kRepairMaxBlockers;"
insert("router_repair.cpp", line, "    trace_ulx_blockers(n, blockers);\n" + line)
