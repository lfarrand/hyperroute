#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const auto board = kr::read_dsn(kr::read_file(argv[1]));
    const int ni = board.net_index("N_DUP_EXPLICIT");
    if (ni < 0) throw std::runtime_error("missing net");
    std::vector<std::string> names;
    for (int i : board.nets.at(ni).pads) {
        const auto& pad = board.pads.at(i);
        if (pad.net != ni) throw std::runtime_error("incorrect pad owner");
        names.push_back(pad.ref + "-" + pad.pin);
    }
    std::sort(names.begin(), names.end());
    const std::vector<std::string> expected{"J_DUP-1", "U_DUP-EP", "U_DUP-EP@1", "U_DUP-EP@2"};
    if (names != expected) throw std::runtime_error("physical pad occurrence mismatch");
    std::string session;
    for (int threads : {1, 2}) {
        kr::RouterOptions options;
        options.threads = threads;
        options.hole_clearance_um = 250;
        options.hole_to_hole_um = 250;
        options.edge_clearance_um = 500;
        const auto result = kr::route_board(board, options);
        const auto& net = result.nets.at(ni);
        if (net.connections != 3 || net.connections_routed != 3 || !krtest::copper_connected(board, result, ni))
            throw std::runtime_error("open-window connectivity mismatch");
        for (const auto& note : result.notes)
            if (note.find("(net N_DUP_EXPLICIT) has no legal grid terminal") != std::string::npos)
                throw std::runtime_error(note);
        for (const std::string pad : {"U_RIM-1", "U_TIGHT-2"}) {
            const auto count = std::count_if(result.notes.begin(), result.notes.end(), [&](const auto& note) {
                return note.starts_with("pad " + pad + " ") && note.find("has no legal grid terminal") != std::string::npos;
            });
            if (count != 1) throw std::runtime_error("expected one blocked-pad warning: " + pad);
        }
        if (!kr::verify_routes(board, result, options).empty()) throw std::runtime_error("verifier finding");
        std::ostringstream ses;
        kr::write_ses(ses, board, result, "glasgow", "fixture");
        if (threads == 2 && ses.str() != session) throw std::runtime_error("worker-count nondeterminism");
        session = ses.str();
        std::cout << threads << " worker(s): four physical memberships, 3/3 copper-connected, "
                     "zero duplicate-net terminal warnings, both genuine blocks, clearance verifier clean\n";
    }
}
