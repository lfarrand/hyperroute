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

# Capture first-touch counts even when a nested trial restores its undo entries.
insert("router_internal.hpp", header, header + """
    std::vector<int> ulx_before_;
    std::vector<int> ulx_trial_counts_;
    long long ulx_trial_total_ = 0;
    void trace_ulx_transaction(int n, int round, bool kept, long long base);
    void trace_ulx_detail(const char* step, int n, int mode, int target, int routed,
                          const char* reason) const;
""".rstrip())
insert("router_repair.cpp", "    undo_.push_back({net, states_[net]});",
       "    if (!ulx_before_.empty() && ulx_before_[net] < 0) ulx_before_[net] = states_[net].routed;\n"
       "    undo_.push_back({net, states_[net]});")
insert("router_repair.cpp", "        bool won = false;",
       "        const long long base = total_routed();\n"
       "        ulx_before_.assign(states_.size(), -1);\n"
       "        ulx_trial_counts_.clear();\n"
       "        ulx_trial_total_ = base;\n"
       "        bool won = false;")
insert("router_repair.cpp", "        if (won) {",
       "        trace_ulx_transaction(n, round, won, base);\n"
       "        ulx_before_.clear();\n"
       "        if (won) {")
insert("router_repair.cpp", "    if (total_routed() > base && clean_since(mark)) {",
       "    if (!ulx_before_.empty()) {\n"
       "        ulx_trial_total_ = total_routed();\n"
       "        for (const auto& state : states_) ulx_trial_counts_.push_back(state.routed);\n"
       "    }\n"
       "    if (total_routed() > base && clean_since(mark)) {")
insert("router_repair.cpp", "        if (out_of_time() || !extra_left()) break;\n        const std::size_t mk",
       "        const bool stopped = out_of_time();\n"
       "        if (stopped || !extra_left()) {\n"
       "            trace_ulx_detail(\"placement\", b, mode, target, states_[b].routed,\n"
       "                             stopped ? \"stop\" : \"work-limit\");\n"
       "            break;\n"
       "        }\n"
       "        const std::size_t mk")
insert("router_repair.cpp", "        if (!reroute(cx, b, mode)) continue;",
       "        if (!reroute(cx, b, mode)) {\n"
       "            trace_ulx_detail(\"placement\", b, mode, target, states_[b].routed, \"seed-unavailable\");\n"
       "            continue;\n"
       "        }")
insert("router_repair.cpp", "        if (clean && r > best_routed) {",
       "        trace_ulx_detail(\"placement\", b, mode, target, r,\n"
       "                         !clean ? \"conflict\" : r < target ? \"short-of-target\" : \"clean\");\n"
       "        if (clean && r > best_routed) {")
insert("router_repair.cpp", "    if (states_[n].routed <= routed0) {",
       "    if (states_[n].routed <= routed0) {\n"
       "        trace_ulx_detail(\"repair-reject\", n, depth, routed0, states_[n].routed,\n"
       "                         extra_spent() >= extra_budget_ ? \"work-limit\" : \"no-gain-found\");")
insert("router_repair.cpp", "    if (!ok) {\n        undo_to(m0);",
       "    if (!ok) {\n"
       "        trace_ulx_detail(\"repair-reject\", n, depth, kRepairMaxBlockers,\n"
       "                         static_cast<int>(blockers.size()),\n"
       "                         static_cast<int>(blockers.size()) > kRepairMaxBlockers ? \"blocker-limit\" : \"locked-blocker\");\n"
       "        undo_to(m0);")
insert("router_repair.cpp", "    if (!clean_since(m0)) {",
       "    if (!clean_since(m0)) {\n"
       "        trace_ulx_detail(\"repair-reject\", n, depth, routed0, states_[n].routed, \"conflict-after-restore\");")
old = """    for (std::size_t i = 0; i < blockers.size(); ++i)
        if (states_[blockers[i]].routed < target[i] && depth > 0 && !out_of_time() && extra_left())
            repair_net(cx, blockers[i], depth - 1, locked);"""
new = """    for (std::size_t i = 0; i < blockers.size(); ++i) {
        const int b = blockers[i];
        if (states_[b].routed >= target[i]) continue;
        const bool stopped = depth > 0 && out_of_time();
        const bool can_retry = depth > 0 && !stopped && extra_left();
        const char* reason = depth <= 0 ? "depth-limit" : stopped ? "stop" :
                             can_retry ? "retry" : "work-limit";
        trace_ulx_detail("blocker-recovery", b, depth, target[i], states_[b].routed, reason);
        if (can_retry) repair_net(cx, b, depth - 1, locked);
    }"""
insert("router_repair.cpp", old, new)
insert("router_endgame.cpp", "        if (pass == 2 && !has_seed) continue;",
       "        if (pass == 2 && !has_seed) {\n"
       "            if (first_pass == 2) trace_ulx_detail(\"cleanup-pass\", n, pass, st.connections, st.routed, \"seed-unavailable\");\n"
       "            continue;\n"
       "        }")
insert("router_endgame.cpp", "        } else if (pass >= 2 && !extra_left()) {\n            break;",
       "        } else if (pass >= 2 && !extra_left()) {\n"
       "            if (first_pass == 2) trace_ulx_detail(\"cleanup-pass\", n, pass, st.connections, st.routed, \"work-limit\");\n"
       "            break;")
insert("router_endgame.cpp", "            if (st.routed <= saved.routed || introduced_conflicts(n, net_conflicts_)) {",
       "            const bool gained = st.routed > saved.routed;\n"
       "            const bool conflict = gained && introduced_conflicts(n, net_conflicts_);\n"
       "            if (first_pass == 2) trace_ulx_detail(\"cleanup-pass\", n, pass, st.connections, st.routed,\n"
       "                conflict ? \"conflict\" : gained ? \"clean\" : extra_spent() >= extra_budget_ ? \"work-limit\" : \"no-gain-found\");\n"
       "            if (!gained || conflict) {")
insert("router.cpp", open_phase, r'''
void GridRouter::trace_ulx_transaction(int n, int round, bool kept, long long base) {
    const char* log = std::getenv("KR_ULX_TRACE");
    if (!log) return;
    std::ofstream out(log, std::ios::app);
    out << "transaction\t" << round << '\t' << b_.nets[n].name << '\t' << kept
        << '\t' << base << '\t' << ulx_trial_total_ << '\t' << total_routed()
        << '\t' << extra_spent() << '\t' << extra_budget_ << '\n';
    for (std::size_t i = 0; i < ulx_before_.size(); ++i)
        if (ulx_before_[i] >= 0)
            out << "touched\t" << b_.nets[i].name << '\t' << ulx_before_[i]
                << '\t' << ulx_trial_counts_[i] << '\t' << states_[i].routed << '\t' << states_[i].connections << '\n';
}

void GridRouter::trace_ulx_detail(const char* step, int n, int mode, int target, int routed,
                                  const char* reason) const {
    const char* log = std::getenv("KR_ULX_TRACE");
    if (spec_master_ || !log || (ulx_before_.empty() && !trace_ulx_target(b_.nets[n].name))) return;
    std::ofstream out(log, std::ios::app);
    out << "detail\t" << step << '\t' << b_.nets[n].name << '\t' << mode << '\t' << target
        << '\t' << routed << '\t' << reason << '\t' << extra_spent() << '\n';
}

''' + open_phase)

# Alias isolation runs the control reader for every subset and changes only net membership.
insert("dsn_reader.cpp", '#include <fstream>', '#include <cstdlib>\n#include <fstream>')
anchor = "            board_.nets.push_back(std::move(net));"
insert("dsn_reader.cpp", anchor, r'''
            if (const char* selection = std::getenv("KR_ULX_ALIAS_SELECTION")) {
                std::ifstream selected(selection);
                std::vector<int> remove;
                for (int id; selected >> id;) remove.push_back(id);
                std::ofstream catalog("aliases.tsv", std::ios::app);
                std::vector<int> seen;
                std::vector<int> kept;
                for (const int p : net.pads) {
                    if (std::find(seen.begin(), seen.end(), p) != seen.end()) {
                        const int id = alias_isolation_id_++;
                        catalog << id << '\t' << net.name << '\t' << board_.pads[p].ref
                                << '-' << board_.pads[p].pin << '\n';
                        if (std::find(remove.begin(), remove.end(), id) != remove.end()) continue;
                    }
                    seen.push_back(p);
                    kept.push_back(p);
                }
                net.pads = std::move(kept);
            }
''' + anchor)
insert("dsn_reader.cpp", "    Board board_;", "    Board board_;\n    int alias_isolation_id_ = 0;")
insert("router_internal.hpp", header, header + """
    void trace_ulx_first_search(int net, std::size_t pad, const std::vector<int>& src,
                                const std::vector<int>& tree, bool seeded, bool found) const;
""".rstrip())
insert("router.cpp", '#include <iomanip>', '#include <iomanip>\n#include <mutex>')
insert("router.cpp", open_phase, r'''
void GridRouter::trace_ulx_first_search(int n, std::size_t pad, const std::vector<int>& src,
                                       const std::vector<int>& tree, bool seeded, bool found) const {
    if (spec_master_ || !std::getenv("KR_ULX_ALIAS_SELECTION")) return;
    static std::mutex lock;
    const std::lock_guard<std::mutex> guard(lock);
    std::ofstream out("first-search.tsv", std::ios::app);
    out << phase_open_.name << '\t' << b_.nets[n].name << '\t' << seeded
        << '\t' << found << '\t' << pad;
    if (pad < b_.nets[n].pads.size()) {
        const auto& p = b_.pads[b_.nets[n].pads[pad]];
        out << '\t' << p.ref << '-' << p.pin;
    } else {
        out << '\t' << "-";
    }
    out << '\t';
    for (int node : src) out << node << ',';
    out << '\t';
    for (int node : tree) out << node << ',';
    out << '\n';
}

''' + open_phase)
insert("router_search.cpp",
       "    std::vector<bool> in_tree(np, false);",
       "    bool ulx_first_search = true;\n    std::vector<bool> in_tree(np, false);")
insert("router_search.cpp",
       "            ok = route_connection(cx, net, src, tree_nodes, path);",
       "            ok = route_connection(cx, net, src, tree_nodes, path);\n"
       "            if (ulx_first_search) {\n"
       "                trace_ulx_first_search(net, best, src, tree_nodes, !seed_pads.empty(), ok);\n"
       "                ulx_first_search = false;\n"
       "            }")
