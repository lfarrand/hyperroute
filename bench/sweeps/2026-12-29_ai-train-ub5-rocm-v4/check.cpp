// SPDX-License-Identifier: AGPL-3.0-or-later
// Read selected rows from the experiment host. Ask the actual item 623 bridge
// to issue its strict item 409 query and check the returned project evidence.
#include "kr/ai_answer_verifier.hpp"

#include <iostream>
#include <string>

int main(int argc, char** argv) {
    using namespace kr::activity;
    if (argc != 7 && argc != 10 && argc != 13) return 2;
    Inspector inspector;
    inspector.set_assistant(true);
    AnswerTurn turn{{1, argv[2], Subject::footprint, argv[6], Field::pads},
                    argv[3], argv[1], argv[4], argv[5], argv[5], {}};
    if (argc >= 10 && std::string(argv[7]) != "-") turn.rows.push_back({PartValue{argv[6], argv[7]}});
    if (argc >= 10) turn.rows.push_back({Connection{Connection::Kind::pad, argv[6], argv[8], argv[9]}});
    if (argc == 13) turn.rows.push_back({Connection{Connection::Kind::pad, argv[10], argv[11], argv[12]}});
    std::string packet = "{\"turn\":\"" + turn.id + "\",\"items\":[";
    for (std::size_t i = 0; i < turn.rows.size(); ++i) {
        if (i) packet += ',';
        packet += "{\"claim\":" + std::to_string(i) + "}";
    }
    packet += "]}";
    AnswerHost host;
    host.current = [&] { return turn; };
    host.next = [&](auto, auto, auto prefix, const auto& allow) {
        return prefix.empty() && allow(packet) ? packet : std::string{};
    };
    host.query = [&](const auto& args) {
        std::string line;
        if (args.size() == 7 && args[3] == "verify_claims" && args[4] == "--strict") {
            std::cout << args.back() << std::endl;
            std::getline(std::cin, line);
        }
        return line;
    };
    auto result = CircuitAdvisorBridge::answer(inspector, host);
    std::cout << result.display(inspector, host.current) << std::endl;
}
