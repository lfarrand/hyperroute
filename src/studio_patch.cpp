// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// One local request per process. Read data only. The host owns file access.
#include "kr/ai_prompt_refiner.hpp"
#include "kr/enclosure_code_mode.hpp"
#include "kr/input_sha256.hpp"
#include "strict_json.hpp"

#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
using Json = kr::detail::JsonValue;

const std::string& text(const Json& value) {
    if (value.kind != Json::Kind::String) throw std::invalid_argument("Expected a string.");
    return value.str_val;
}

void process(const Json& request) {
    const auto& fields = request.obj_val;
    if (fields.contains("pcb")) {
        const auto pcb = kr::read_kicad_pcb(text(fields.at("pcb")));
        if (!fields.contains("script")) {
            std::cout << kr::generate_starter_enclosure_script(pcb);
            return;
        }
        const auto solid = kr::compile_enclosure_script(pcb, text(fields.at("script")));
        if (!solid.exportable() || !solid.collisions().empty())
            throw std::invalid_argument("The enclosure failed the solid or fit check.");
        std::cout << kr::input_sha256(solid.export_bytes(kr::EnclosureFormat::Stl));
        return;
    }

    kr::ai_refiner::CoDesignState state;
    auto bind = [&](const char* name, auto& target) {
        const auto& values = fields.at(name);
        if (values.kind != Json::Kind::Object) throw std::invalid_argument("Expected a reference map.");
        for (const auto& [id, value] : values.obj_val) target.emplace(id, text(value));
    };
    bind("components", state.components);
    bind("parts", state.bom_parts);
    bind("models", state.spice_models);
    bind("edges", state.connector_edges);
    const auto& height = fields.at("height");
    const auto& revision = fields.at("revision");
    const auto& manual = fields.at("manual");
    if (height.kind != Json::Kind::Number || height.num_val <= 0 || !revision.is_int ||
        revision.int_val < 0 || manual.kind != Json::Kind::Array)
        throw std::invalid_argument("Check the height, revision and manual edits.");
    state.enclosure_parameters["height_mm"] = height.num_val;
    for (const auto& path : manual.arr_val) state.manually_edited.insert(text(path));
    auto turn = kr::ai_refiner::preview_codesign(std::move(state), text(fields.at("prompt")),
                                                static_cast<std::size_t>(revision.int_val));
    std::cout << turn.to_json();
}
}  // namespace

int main() try {
    std::string input;
    char buffer[8192];
    while (std::cin.read(buffer, sizeof buffer) || std::cin.gcount()) {
        input.append(buffer, static_cast<std::size_t>(std::cin.gcount()));
        if (input.size() > 32 * 1024 * 1024) throw std::invalid_argument("The request exceeds 32 MiB.");
    }
    Json request;
    std::string error;
    if (!kr::detail::StrictJsonParser(input).parse(request, error)) throw std::invalid_argument(error);
    process(request);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
