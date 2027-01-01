// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "cli_route.hpp"
#include "kr/copper_connected.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/native_board_model.hpp"
#include "kr/ses_writer.hpp"
#include <pybind11/pybind11.h>
#include <pybind11/stl/filesystem.h>
#include <memory>
#include <sstream>

namespace py = pybind11;

namespace {
using Input = kr::detail::RouteInput;

struct Result {
    std::shared_ptr<Input> input;
    kr::detail::RouteOutput route;
};

std::shared_ptr<Input> import_srj(const std::string& text) {
    py::gil_scoped_release release;
    return std::make_shared<Input>(Input{"board.srj", kr::parse_srj(text), {}});
}

std::shared_ptr<Input> read_board(const std::filesystem::path& path) {
    py::gil_scoped_release release;
    auto input = std::make_shared<Input>();
    input->path = std::filesystem::absolute(path).string();
    if (path.extension() == ".kicad_pcb" || path.extension() == ".hr")
        input->native_text = kr::load_native_board_for_routing(input->path).pcb.raw_text;
    else if (path.extension() == ".srj" || path.extension() == ".json")
        input->problem = kr::parse_srj(kr::read_file(input->path));
    else
        input->problem.board = kr::read_dsn(kr::read_file(input->path));
    return input;
}

Result route(const std::shared_ptr<Input>& input, int threads) {
    py::gil_scoped_release release;
    return {input, kr::detail::execute_route_job(*input, threads)};
}

bool verify(const Input& input, const Result& result) {
    py::gil_scoped_release release;
    if (&input != result.input.get()) throw std::invalid_argument("route belongs to another board");
    const auto& b = result.route.board;
    const auto& r = result.route.copper;
    if (!result.route.clear || b.connections_not_attempted || !b.pins_not_found.empty() ||
        r.connections_off_board || r.connections_routed != r.connections) return false;
    if (!input.problem.source.empty()) return kr::srj_connected(b, r);
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        if (!kr::copper_connected(b, r, static_cast<int>(i), true)) return false;
    return true;
}

std::string export_srj(const Input& input, const Result& result) {
    py::gil_scoped_release release;
    if (&input != result.input.get() || input.problem.source.empty() || !result.route.clear)
        throw std::invalid_argument("route requires its original SRJ board and a clean clearance check");
    return kr::export_srj_traces(input.problem, result.route.copper);
}

py::bytes session(const Result& result, std::string filename) {
    std::ostringstream out;
    {
        py::gil_scoped_release release;
        const auto path = std::filesystem::path(result.input->path).filename();
        if (filename.empty()) filename = path.filename().replace_extension(".ses").string();
        kr::write_ses(out, result.route.board, result.route.copper, filename, path.string());
    }
    return py::bytes(out.str());
}
}  // namespace

PYBIND11_MODULE(hyperroute, m) {
    py::class_<Input, std::shared_ptr<Input>>(m, "Board");
    py::class_<Result>(m, "RouteResult")
        .def_property_readonly("expansions", [](const Result& r) { return r.route.copper.expansions; })
        .def_property_readonly("connections_routed", [](const Result& r) { return r.route.copper.connections_routed; })
        .def("session", &session, py::arg("filename") = "");
    m.def("read_board", &read_board, py::arg("path"), "Read a DSN, native (.hr/.kicad_pcb) or SRJ (.srj/.json) file.");
    m.def("route", &route, py::arg("board").none(false), py::arg("threads") = 0);
    m.def("verify", &verify, py::arg("board"), py::arg("result"), "Check clearance and connectivity.");
    m.def("import_srj", &import_srj, py::arg("json"));
    m.def("export_srj", &export_srj, py::arg("board"), py::arg("result"));
}
