// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/ai_tool_orchestrator.hpp"
#include "kr/ai_native_worker_protocol.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/native_board_model.hpp"
#include "kr/spice_sim.hpp"
#include "strict_json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>

namespace kr::ai {
namespace {
using Json = detail::JsonValue;
using Kind = Json::Kind;
using std::size_t;
using std::string;

void check(bool valid) {
    if (!valid) throw std::invalid_argument("Invalid engineering snapshot");
}

// Consume each key once. Reject extra fields, including model instructions,
// measurement overrides, file paths and simulator commands.
struct Object {
    Json& value;

    Json take(const char* key) {
        auto field = value.obj_val.extract(key);
        check(!field.empty());
        return std::move(field.mapped());
    }
    bool has(const char* key) const { return value.obj_val.contains(key); }
    void finish() const { check(value.kind == Kind::Object && value.obj_val.empty()); }
    bool flag(const char* key, bool fallback = false) {
        if (!has(key)) return fallback;
        auto v = take(key);
        check(v.kind == Kind::Bool);
        return v.bool_val;
    }
    string text(const char* key) {
        auto v = take(key);
        check(v.kind == Kind::String && !v.str_val.empty() && v.str_val.find('\0') == string::npos);
        return std::move(v.str_val);
    }
    size_t index(const char* key) {
        auto v = take(key);
        check(v.kind == Kind::Number && v.is_int && v.int_val >= 0 && v.int_val <= 1000000);
        return static_cast<size_t>(v.int_val);
    }
    double number(const char* key) {
        auto v = take(key);
        check(v.kind == Kind::Number && std::isfinite(v.num_val));
        return v.num_val;
    }
    std::vector<Json> list(const char* key, size_t max) {
        auto v = take(key);
        check(v.kind == Kind::Array && v.arr_val.size() <= max);
        return std::move(v.arr_val);
    }
    PadPair pads() { return {index("from"), index("to")}; }
};

Obstacle obstacle(Json v) {
    Object o{v};
    using K = Obstacle::Kind;
    const auto kind = o.has("wire") ? K::Wire : o.has("pad") ? K::Pad : K::Keepout;
    const auto id = o.index(kind == K::Wire ? "wire" : kind == K::Pad ? "pad" : "keepout");
    o.finish();
    return {kind, id};
}

TraceProfile profile(Object& o) {
    TraceProfile t{};
    auto& g = t.geometry;
    const auto type = o.text("topology");
    check(type == "microstrip" || type == "stripline");
    g.topology = type == "microstrip" ? ImpedanceTopology::Microstrip : ImpedanceTopology::SymmetricStripline;
    g.dielectric_h1_um = g.dielectric_h2_um = o.number("height_um");
    g.dielectric_er1 = g.dielectric_er2 = o.number("er");
    g.copper_thickness_um = o.number("thickness_um");
    t.width_um = o.number("width_um");
    if (o.has("gap_um")) t.gap_um = o.number("gap_um");
    return t;
}

ComponentMission mission(Object& o, const Board& board) {
    ComponentMission m;
    m.reference = board.pads.at(o.index("pad")).ref;
    const auto kind = o.text("class");
    check(kind == "resistor" || kind == "mosfet");
    m.kind = kind == "resistor" ? StressClass::Resistor : StressClass::MOSFET;
    m.ambient_c = o.number("ambient_c");
    m.thermal.theta_ja = o.number("theta_ja");
    if (o.has("voltage_v")) m.ratings.voltage_v = o.number("voltage_v");
    if (o.has("current_a")) m.ratings.current_a = o.number("current_a");
    if (o.has("power_w")) m.ratings.power_w = o.number("power_w");
    if (o.has("max_temperature_c")) m.ratings.max_temperature_c = o.number("max_temperature_c");
    if (o.has("soa")) {
        for (auto& point : o.list("soa", 128)) {
            Object p{point};
            m.ratings.soa.push_back({p.number("width_s"), p.number("power_w")});
            p.finish();
        }
    }
    for (auto& point : o.list("waveform", 1000)) {
        Object p{point};
        m.waveform.push_back({p.number("t_s"), p.number("voltage_v"), p.number("current_a")});
        p.finish();
    }
    return m;
}

Datasheet key(Object& o) {
    auto table = o.text("table");
    check(table == "pin" || table == "abs_max" || table == "thermal");
    return {o.index("part"), table == "pin" ? Table::Pin :
            table == "abs_max" ? Table::AbsoluteMaximum : Table::Thermal, o.index("row")};
}

// Generate one operating point from numeric elements only. Never accept
// SPICE text. The worker sandbox also applies to the local solver.
string circuit(Object& o) {
    string deck;
    size_t id = 0;
    for (auto& element : o.list("elements", 128)) {
        Object e{element};
        auto type = e.text("type");
        check(type == "R" || type == "V" || type == "I");
        const auto a = e.index("a"), b = e.index("b");
        const double value = e.number("value");
        check(a != b && (type != "R" || value > 0));
        e.finish();
        char buf[64];
        const auto [end, ec] = std::to_chars(buf, buf + sizeof(buf), value);
        check(ec == std::errc{});
        deck += type + std::to_string(++id) + " " + std::to_string(a) + " " + std::to_string(b) +
                " " + string(buf, end) + "\n";
    }
    check(id > 0);
    return deck + ".op\n.probe " + std::to_string(o.index("node")) + "\n";
}

struct Snapshot {
    Board board;
    EngineeringHost host{board};
    std::vector<SheetCell> cells;
    std::vector<string> circuits;
    std::vector<FixedWire> edits;

    EngineeringCall grant(Object& o) {
        const auto name = o.text("tool");
        if (name == "query_net_topology") return Topology{o.pads()};
        if (name == "measure_pad_distance") {
            Distance d{o.pads()};
            if (o.has("return")) {
                auto v = o.take("return");
                Object back{v};
                d.return_pads = back.pads();
                back.finish();
            }
            return d;
        }
        if (name == "check_clearance")
            return Clearance{obstacle(o.take("a")), obstacle(o.take("b")), o.number("minimum_um")};
        if (name == "compute_trace_impedance") {
            host.traces.push_back(profile(o));
            return TraceImpedance{host.traces.size() - 1};
        }
        if (name == "check_bom_derating") {
            host.missions.push_back(mission(o, board));
            return Derating{host.missions.size() - 1};
        }
        if (name == "extract_datasheet_table") return key(o);
        if (name == "run_ngspice_probe") {
            circuits.push_back(circuit(o));
            return NgspiceProbe{circuits.size() - 1, o.index("max_steps")};
        }
        check(name == "run_drc_copy");
        const auto [from, to] = o.pads();
        const auto& a = board.pads.at(from);
        const auto& b = board.pads.at(to);
        const auto layer = static_cast<int>(o.index("layer"));
        const auto width = o.number("width_um");
        check(a.net >= 0 && a.net == b.net && a.on_layer(layer) && b.on_layer(layer) &&
              norm(a.pos - b.pos) > 0 && width > 0 && width <= 1000000);
        edits.push_back({a.net, layer, width, {a.pos, b.pos}});
        return DrcCopy{edits.size() - 1};
    }

    void bind(std::stop_token stop) {
        host.lookup = [this](Datasheet k) -> std::optional<SheetCell> {
            const SheetCell* match = nullptr;
            for (const auto& c : cells) {
                if (c.key.part != k.part || c.key.table != k.table || c.key.row != k.row) continue;
                if (match) return {};
                match = &c;
            }
            if (!match) return {};
            return *match;
        };
        host.ngspice = [this, stop](Board, NgspiceProbe probe) -> std::optional<ai_reasoning::SpiceResult> {
            SpiceOptions opts;
            opts.engine = "ngspice";
            opts.stop = stop;
            // The plot API needs two slots. The generated .op has one sample.
            opts.max_points = std::max<size_t>(2, probe.max_steps);
            try {
                const auto result = simulate_spice(circuits.at(probe.circuit), opts);
                if (result.passed && result.probes.size() == 1 && result.probes[0].samples.size() == 1)
                    return ai_reasoning::SpiceResult{1, {{"voltage", {result.probes[0].samples[0].real(), "V"}}}};
            } catch (const std::runtime_error&) {
                // The solver is optional. Never substitute a different result.
            }
            return {};
        };
        host.apply_edit = [this](Board& copy, size_t id) {
            copy.fixed_wires.push_back(edits.at(id));
            return true;
        };
        host.drc = [this](const Board& copy) {
            // The verifier checks new routes against existing copper.
            RouteResult routes;
            routes.nets.resize(board.nets.size());
            if (copy.fixed_wires.size() > board.fixed_wires.size()) {
                const auto& w = copy.fixed_wires.back();
                routes.nets.at(w.net).wires.push_back({w.layer, w.width, w.pts});
            }
            Findings ids;
            for (const auto& violation : verify_routes(board, routes, {}))
                ids.push_back(violation.what + ":" + std::to_string(violation.net_a) + ":" +
                              std::to_string(violation.net_b) + ":" + std::to_string(violation.where.x) +
                              ":" + std::to_string(violation.where.y));
            return ids;
        };
    }
};
}  // namespace

EngineeringAnswer run_engineering(const ai_worker_proto::Request& request,
                                  const EngineeringToolOrchestrator::Decode& decode,
                                  const ObserveTool& observe, std::stop_token stop) {
    Json value;
    string error;
    check(detail::StrictJsonParser(request.snapshot).parse(value, error));
    Object root{value};
    Snapshot snapshot;
    if (root.has("dsn") || root.has("kicad_pcb")) {
        if (root.has("dsn")) snapshot.board = read_dsn(root.text("dsn"));
        else snapshot.board = make_native_board_for_routing(
            read_kicad_input(root.text("kicad_pcb"), "selection.kicad_pcb"), {}, {}).board;
        const auto& b = snapshot.board;
        check(b.warnings.empty() && b.pins_not_found.empty() && b.pads.size() <= 16384);
    }
    if (root.has("links")) {
        for (auto& link : root.list("links", 4096)) {
            Object pair{link};
            const auto endpoints = pair.pads();
            check(endpoints.first < snapshot.board.pads.size() && endpoints.second < snapshot.board.pads.size());
            snapshot.host.links.push_back(endpoints);
            pair.finish();
        }
    }
    if (root.has("cells")) {
        for (auto& v : root.list("cells", 1024)) {
            Object cell{v};
            SheetCell c{key(cell), cell.text("file"), cell.index("page"), cell.text("field"), {}};
            if (cell.has("unit")) c.value = ai_reasoning::Quantity{cell.number("value"), cell.text("unit")};
            else c.value = cell.text("value");
            cell.finish();
            snapshot.cells.push_back(std::move(c));
        }
    }
    EngineeringQuestion q{request.prompt, {}, static_cast<size_t>(request.max_steps),
                          root.flag("requires_datasheet"), root.flag("requires_3d_em")};
    for (auto& v : root.list("grants", 64)) {
        Object o{v};
        q.grants.push_back({snapshot.grant(o), o.flag("required", true)});
        o.finish();
    }
    root.finish();
    snapshot.bind(stop);
    return EngineeringToolOrchestrator::run(q, snapshot.host, decode, observe, stop);
}
}  // namespace kr::ai
