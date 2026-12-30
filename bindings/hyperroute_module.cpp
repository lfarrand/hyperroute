// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Optional module only. Do not add this translation unit to kr_core.
#include "kr/copper_connected.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/native_board_model.hpp"
#include "kr/ses_writer.hpp"
#include "kr/srj_io.hpp"
#include <pybind11/pybind11.h>
#include <pybind11/stl/filesystem.h>
#include <fstream>
#include <memory>
#include <sstream>

namespace py = pybind11;

namespace {
struct Input {
    kr::SrjProblem problem;
    std::string filename;
    std::optional<kr::DruRuleEngine> engine; // owns the rule pointer in problem.options
};

struct Result {
    std::shared_ptr<Input> input;
    kr::RouterOptions options;
    kr::RouteResult copper;
};

std::shared_ptr<Input> import_srj(const std::string& text) {
    py::gil_scoped_release release;
    return std::make_shared<Input>(Input{kr::parse_srj(text), "board.srj", {}});
}

std::shared_ptr<Input> read_board(const std::filesystem::path& path) {
    py::gil_scoped_release release;
    auto input = std::make_shared<Input>();
    input->filename = path.filename().string();
    if (path.extension() == ".kicad_pcb" || path.extension() == ".hr") {
        auto model = kr::load_native_board_for_routing(path.string());
        input->problem.options = model.options();
        input->problem.board = std::move(model.board);
        input->engine = std::move(model.engine);
        if (input->engine) input->problem.options.dru_engine = &*input->engine;
        input->problem.options.stackup = std::move(model.pcb.stackup);
        return input;
    }
    std::ifstream stream(path, std::ios::binary);
    if (!stream) throw std::invalid_argument("cannot open board");
    std::string text{std::istreambuf_iterator<char>(stream), {}};
    if (path.extension() == ".srj" || path.extension() == ".json")
        input->problem = kr::parse_srj(text);
    else
        input->problem.board = kr::read_dsn(text);
    return input;
}

Result route(std::shared_ptr<Input> input, int threads) {
    py::gil_scoped_release release;
    if (threads < 0 || threads > 1024) throw std::invalid_argument("threads outside 0..1024");
    auto options = input->problem.options;
    options.threads = threads;
    auto copper = kr::route_board(input->problem.board, options);
    return {std::move(input), std::move(options), std::move(copper)};
}

bool verify(const Input& input, const Result& result) {
    py::gil_scoped_release release;
    if (&input != result.input.get()) throw std::invalid_argument("route belongs to another board");
    const auto& b = input.problem.board;
    const auto& r = result.copper;
    if (b.connections_not_attempted || r.connections_off_board ||
        r.connections_routed != r.connections || !kr::verify_routes(b, r, result.options).empty()) return false;
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        if (!kr::copper_connected(b, r, static_cast<int>(i), true)) return false;
    return true;
}

std::string export_srj(const Input& input, const Result& result) {
    py::gil_scoped_release release;
    if (&input != result.input.get() || input.problem.source.empty())
        throw std::invalid_argument("route requires its original SRJ board");
    return kr::export_srj_traces(input.problem, result.copper);
}

py::bytes session(const Result& result, std::string filename) {
    std::ostringstream out;
    {
        py::gil_scoped_release release;
        const auto& input = *result.input;
        if (filename.empty()) filename = std::filesystem::path(input.filename).replace_extension(".ses").string();
        kr::write_ses(out, input.problem.board, result.copper, filename, input.filename);
    }
    return py::bytes(out.str());
}
}  // namespace

PYBIND11_MODULE(hyperroute, m) {
    py::class_<Input, std::shared_ptr<Input>>(m, "Board");
    py::class_<Result>(m, "RouteResult")
        .def_property_readonly("expansions", [](const Result& r) { return r.copper.expansions; })
        .def_property_readonly("connections_routed", [](const Result& r) { return r.copper.connections_routed; })
        .def("session", &session, py::arg("filename") = "");
    m.def("read_board", &read_board, py::arg("path"), "Read a DSN, native (.hr/.kicad_pcb) or SRJ (.srj/.json) file.");
    m.def("route", &route, py::arg("board").none(false), py::arg("threads") = 0);
    m.def("verify", &verify, py::arg("board"), py::arg("result"), "Check clearance and connectivity.");
    m.def("import_srj", &import_srj, py::arg("json"));
    m.def("export_srj", &export_srj, py::arg("board"), py::arg("result"));
}
