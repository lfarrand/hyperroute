// SPDX-License-Identifier: AGPL-3.0-or-later
// Private pipe for tools/drc_refill_repair.py. No board file is open for write.
#include "kr/drc_refill_repair.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
using namespace kr::refill;

std::vector<Finding> findings() {
    std::size_t count;
    std::cin >> count;
    std::vector<Finding> result(count);
    for (auto& items : result) {
        std::size_t size;
        std::cin >> size;
        items.resize(size);
        for (auto& item : items)
            std::cin >> item.id >> std::quoted(item.net) >> std::quoted(item.layer)
                     >> item.position.x >> item.position.y;
    }
    return result;
}

kr::Vec2 um(Point p) { return {p.x / 1000.0, p.y / -1000.0}; }

Check verify(kr::Board board, const Tracks& trial, int window) {
    kr::RouteResult route;
    route.nets.resize(board.nets.size());
    for (const auto& c : trial) {
        if (!c.generated) continue;  // The input DSN has all the fixed copper.
        int net = board.net_index(c.net);
        int layer = board.layer_index(c.layer);
        if (net < 0 || layer < 0) return {"The DSN has no net or layer for " + c.id, {}};
        if (c.drill) {
            int last = static_cast<int>(board.layers.size()) - 1;
            if (layer != 0 || board.layer_index(c.end_layer) != last)
                return {"The via does not go through the board", {}};
            route.nets[net].vias.push_back({static_cast<int>(board.vias.size()), um(c.a)});
            board.vias.push_back({c.id, c.width / 1000.0, c.drill / 1000.0, 0, last});
        } else {
            route.nets[net].wires.push_back({layer, c.width / 1000.0, {um(c.a), um(c.b)}});
        }
    }
    const auto errors = kr::verify_routes(board, route, {});
    if (!errors.empty()) return {"Exact check: " + errors.front().what, {}};

    std::cout << "trial " << window << '\n';
    for (const auto& c : trial)
        std::cout << (c.source.empty() ? c.id : c.source) << ' ' << c.a.x << ' ' << c.a.y << ' ' << c.b.x << ' ' << c.b.y << '\n';
    std::cout << "end" << std::endl;
    std::string rejection;
    std::cin >> std::quoted(rejection);
    return {rejection, findings()};
}

int run() {
    std::ifstream file("input.dsn", std::ios::binary);
    if (!file) throw std::runtime_error("Cannot read input.dsn");
    const auto board = kr::read_dsn(std::string(std::istreambuf_iterator<char>(file), {}));
    std::cin.exceptions(std::ios::failbit | std::ios::badbit);
    Limits limits;
    std::size_t count;
    std::cin >> limits.rounds >> limits.radius >> limits.nets >> limits.expansions >> count;
    Tracks tracks(count);
    for (auto& c : tracks)
        std::cin >> c.id >> std::quoted(c.net) >> std::quoted(c.layer) >> std::quoted(c.end_layer)
                 >> c.a.x >> c.a.y >> c.b.x >> c.b.y >> c.width >> c.drill
                 >> c.movable >> c.generated >> c.anchors >> c.pads;
    const auto report = repair(tracks, findings(), limits, [&](const Tracks& trial, int window) {
        return verify(board, trial, window);
    });
    for (const auto& reason : report.reasons) std::cout << "reject " << reason << '\n';
    std::cout << "result " << report.accepted << ' ' << report.expansions << '\n';
    return 0;
}
}  // namespace

int main() {
    try {
        return run();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
