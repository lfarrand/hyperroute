from pathlib import Path

def edit(file, before, after):
    target = Path(file)
    text = target.read_text()
    if text.count(before) != 1:
        raise ValueError(f"{file}: target count {text.count(before)} for {before[:70]}")
    target.write_text(text.replace(before, after))

ng = "src/router_negotiate.cpp"
eg = "src/router_endgame.cpp"
edit(ng, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <fstream>')
edit(ng, "    std::vector<int> todo = order;", r'''    std::ofstream trace("ulx-state.tsv");
    auto snapshot = [&](const std::string& phase_name) {
        for (int n : order) {
            std::vector<std::pair<int,int>> edges;
            for (const auto& conn : states_[n].conns) {
                for (std::size_t i=1; i<conn.nodes.size(); ++i)
                    edges.push_back(std::minmax(conn.nodes[i-1],conn.nodes[i]));
            }
            std::sort(edges.begin(),edges.end());
            edges.erase(std::unique(edges.begin(),edges.end()),edges.end());
            std::uint64_t hash = 14695981039346656037ULL;
            for (auto [x,y] : edges) {
                hash = (hash ^ static_cast<std::uint32_t>(x)) * 1099511628211ULL;
                hash = (hash ^ static_cast<std::uint32_t>(y)) * 1099511628211ULL;
            }
            trace << phase_name << '\t' << b_.nets[n].name << '\t' << states_[n].connections
                  << '\t' << states_[n].routed << '\t' << edges.size() << '\t' << hash << '\n';
        }
    };
    std::vector<int> todo = order;''')
for anchor, phase in [
    ("        route_pass(todo, (opt_.partial_negotiation || tail) && iter > 0);", '"negotiate " + std::to_string(iter+1)'),
    ("    settle_conflicts(cx, order, t);", '"settle"'),
    ("    second_chance(cx, order, 0, t);", '"second chance"'),
    ("        const int gained = repair_round(cx, order, round);", '"repair " + std::to_string(round)'),
    ("        cleanup(res, order);", '"cleanup"'),
    ("        second_chance(cx, order, 2, t);", '"last chance"'),
]:
    edit(ng, anchor, anchor+"\n"+anchor[:len(anchor)-len(anchor.lstrip())]+"snapshot("+phase+");")
edit(eg, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <fstream>\n#include <cstdlib>\n#include <stdexcept>')
edit(eg, "    net_conflicts_.assign(states_.size(), 0);", r'''    const std::string mode = std::getenv("ULX_ARM") ? std::getenv("ULX_ARM") : "";
    std::vector<int> rank(states_.size());
    for (std::size_t i=0;i<states_.size();++i) rank[i]=states_[i].connections;
    if (mode=="main") {
        std::ofstream out("ulx-rank.txt");
        for (auto v:rank) out<<v<<'\n';
    }
    if (mode=="old-rank") {
        std::ifstream in("ulx-rank.txt");
        for (auto& v:rank) if (!(in>>v)) throw std::runtime_error("incomplete main rank");
    }
    std::ofstream victims("ulx-victims.tsv");
    net_conflicts_.assign(states_.size(), 0);''')
edit(eg, "        int worst = -1, wc = 0, wconn = 0;", "        int worst = -1, wc = 0, wconn = 0;\n        std::size_t victim_steps=0;")
edit(eg, """            int conn = states_[n].connections;
            if (worst < 0 || conn < wconn || (conn == wconn && c > wc)) {""", """            int conn = mode=="old-rank" ? rank[n] : states_[n].connections;
            std::size_t steps = 0;
            if (mode=="copper-tie")
                for (const auto& path:states_[n].conns)
                    if (!path.nodes.empty()) steps += path.nodes.size()-1;
            if (worst < 0 || conn < wconn || (conn == wconn && (c > wc || (c == wc && steps < victim_steps)))) {
                victim_steps = steps;""")
edit(eg, "        ++t.resolved;", "        victims << guard << '\\t' << b_.nets[worst].name << '\\t' << wconn << '\\t' << wc << '\\n';\n        ++t.resolved;")
