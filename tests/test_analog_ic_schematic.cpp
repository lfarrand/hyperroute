// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/analog_ic_schematic.hpp"
#include "kr/cli.hpp"
#include "kr/input_sha256.hpp"
#include "kr/pdk_registry.hpp"

#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace kr::analog_ic;

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        static std::atomic<int> counter{0};
        path = fs::temp_directory_path() /
               ("kr_analog_ic_test_" + tag + "_" + std::to_string(counter.fetch_add(1)));
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    fs::path write(const std::string& rel, const std::string& content) const {
        const fs::path p = path / rel;
        fs::create_directories(p.parent_path());
        std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        return p;
    }
};

fs::path synth180_manifest() {
    return fs::path(KR_SOURCE_DIR) / "tests" / "fixtures" / "pdk_synth180" / "pdk_manifest.json";
}

kr::pdk::PdkRegistry make_synth180_registry() {
    kr::pdk::PdkRegistry reg;
    const auto res = reg.register_pdk(synth180_manifest());
    REQUIRE(res.valid);
    return reg;
}

// Build a canonical hierarchical analog IC schematic:
//   ota_test_cell (top)
//     ├── X_MIRROR (current_mirror: M_REF, M_OUT) with W_MIR=2.5, RATIO=${W_SCALE}
//     ├── X_DIFF   (diff_pair: M_INP, M_INN, M_LP, M_LN) with W_IN=2*${W_UNIT}, NF_IN=4
//     ├── R_BIAS   (res_poly: 3-terminal P/N/B)
//     └── C_COMP   (cap_mim: 2-terminal TOP/BOT)
AnalogIcSchematic make_ota_hierarchical_schematic() {
    AnalogIcSchematic s;
    s.schema = std::string(kSchematicSchema);
    s.name = "ota_diff_pair_mirror_test";
    s.pdk_id = "synthfoundry-open180-1.0.0-1p5m";
    s.model_corner = "tt";
    s.length_unit = "um";
    s.top_cell = "ota_test_cell";
    s.global_params = {{"W_UNIT", "2.0"}, {"L_MIN", "0.18"}};
    s.supplies = {
        {"VDD", "power", 1.8, true},
        {"VSS", "ground", 0.0, true},
    };
    s.sim_directives = {
        "VDD VDD 0 1.8",
        "VSS VSS 0 0",
        ".op",
    };

    // Cell 1: current_mirror
    SchematicCell mirror;
    mirror.name = "current_mirror";
    mirror.ports = {"IREF", "IOUT", "VDD", "VSS"};
    mirror.default_params = {{"W_MIR", "2.0"}, {"L_MIR", "0.36"}, {"NF_MIR", "2"}, {"RATIO", "1"}};
    {
        DeviceInstance m_ref;
        m_ref.instance_id = "M_REF";
        m_ref.device_name = "nmos_1v8";
        m_ref.terminals = {{"D", "IREF"}, {"G", "IREF"}, {"S", "VSS"}, {"B", "VSS"}};
        m_ref.params.w_expr = "${W_MIR}";
        m_ref.params.l_expr = "${L_MIR}";
        m_ref.params.nf_expr = "${NF_MIR}";
        m_ref.params.m = 1;
        m_ref.x_um = 10.0;
        m_ref.y_um = 20.0;
        mirror.devices.push_back(std::move(m_ref));

        DeviceInstance m_out;
        m_out.instance_id = "M_OUT";
        m_out.device_name = "nmos_1v8";
        m_out.terminals = {{"D", "IOUT"}, {"G", "IREF"}, {"S", "VSS"}, {"B", "VSS"}};
        m_out.params.w_expr = "${W_MIR}";
        m_out.params.l_expr = "${L_MIR}";
        m_out.params.nf_expr = "${NF_MIR}";
        m_out.params.m_expr = "${RATIO}";
        m_out.x_um = 30.0;
        m_out.y_um = 20.0;
        mirror.devices.push_back(std::move(m_out));
    }

    // Cell 2: diff_pair with PMOS active current-mirror load
    SchematicCell diff;
    diff.name = "diff_pair";
    diff.ports = {"INP", "INN", "OUTP", "OUTN", "TAIL", "VDD", "VSS"};
    diff.default_params = {
        {"W_IN", "4.0"}, {"L_IN", "${L_MIN}"}, {"NF_IN", "4"},
        {"W_LOAD", "3.0"}, {"L_LOAD", "0.36"},
    };
    {
        DeviceInstance m_inp;
        m_inp.instance_id = "M_INP";
        m_inp.device_name = "nmos_1v8";
        m_inp.terminals = {{"D", "OUTN"}, {"G", "INP"}, {"S", "TAIL"}, {"B", "VSS"}};
        m_inp.params.w_expr = "${W_IN}";
        m_inp.params.l_expr = "${L_IN}";
        m_inp.params.nf_expr = "${NF_IN}";
        m_inp.params.m = 1;
        diff.devices.push_back(std::move(m_inp));

        DeviceInstance m_inn;
        m_inn.instance_id = "M_INN";
        m_inn.device_name = "nmos_1v8";
        m_inn.terminals = {{"D", "OUTP"}, {"G", "INN"}, {"S", "TAIL"}, {"B", "VSS"}};
        m_inn.params.w_expr = "${W_IN}";
        m_inn.params.l_expr = "${L_IN}";
        m_inn.params.nf_expr = "${NF_IN}";
        m_inn.params.m = 1;
        diff.devices.push_back(std::move(m_inn));

        DeviceInstance m_lp;
        m_lp.instance_id = "M_LP";
        m_lp.device_name = "pmos_1v8";
        m_lp.terminals = {{"D", "OUTN"}, {"G", "OUTN"}, {"S", "VDD"}, {"B", "VDD"}};
        m_lp.params.w_expr = "${W_LOAD}";
        m_lp.params.l_expr = "${L_LOAD}";
        m_lp.params.nf = 2;
        m_lp.params.m = 1;
        diff.devices.push_back(std::move(m_lp));

        DeviceInstance m_ln;
        m_ln.instance_id = "M_LN";
        m_ln.device_name = "pmos_1v8";
        m_ln.terminals = {{"D", "OUTP"}, {"G", "OUTN"}, {"S", "VDD"}, {"B", "VDD"}};
        m_ln.params.w_expr = "${W_LOAD}";
        m_ln.params.l_expr = "${L_LOAD}";
        m_ln.params.nf = 2;
        m_ln.params.m = 1;
        diff.devices.push_back(std::move(m_ln));
    }

    // Cell 3: Hierarchical test cell uniting diff_pair + current_mirror + passives
    SchematicCell top;
    top.name = "ota_test_cell";
    top.ports = {"INP", "INN", "OUTP", "OUTN", "IREF", "VDD", "VSS"};
    top.default_params = {{"W_SCALE", "2"}};
    top.local_nets = {"TAIL", "N_BIAS"};
    {
        SubcellInstance x_mir;
        x_mir.instance_id = "X_MIRROR";
        x_mir.cell_name = "current_mirror";
        x_mir.port_connections = {
            {"IREF", "IREF"}, {"IOUT", "TAIL"}, {"VDD", "VDD"}, {"VSS", "VSS"}};
        x_mir.param_overrides = {{"W_MIR", "2.5"}, {"RATIO", "${W_SCALE}"}};
        x_mir.x_um = 100.0;
        x_mir.y_um = 50.0;
        top.subcells.push_back(std::move(x_mir));

        SubcellInstance x_diff;
        x_diff.instance_id = "X_DIFF";
        x_diff.cell_name = "diff_pair";
        x_diff.port_connections = {
            {"INP", "INP"}, {"INN", "INN"}, {"OUTP", "OUTP"}, {"OUTN", "OUTN"},
            {"TAIL", "TAIL"}, {"VDD", "VDD"}, {"VSS", "VSS"}};
        x_diff.param_overrides = {{"W_IN", "2 * ${W_UNIT} + 0.5"}, {"NF_IN", "4"}};
        x_diff.x_um = 200.0;
        x_diff.y_um = 50.0;
        top.subcells.push_back(std::move(x_diff));

        DeviceInstance r_bias;
        r_bias.instance_id = "R_BIAS";
        r_bias.device_name = "res_poly";
        r_bias.terminals = {{"P", "VDD"}, {"N", "IREF"}, {"B", "VSS"}};
        r_bias.params.w = 1.0;
        r_bias.params.l = 5.0;
        r_bias.params.m = 1;
        r_bias.params.extra_params = {{"r", "10k"}};
        top.devices.push_back(std::move(r_bias));

        DeviceInstance c_comp;
        c_comp.instance_id = "C_COMP";
        c_comp.device_name = "cap_mim";
        c_comp.terminals = {{"TOP", "OUTP"}, {"BOT", "OUTN"}};
        c_comp.params.w = 10.0;
        c_comp.params.l = 10.0;
        c_comp.params.m = 2;
        c_comp.params.extra_params = {{"c", "500f"}};
        top.devices.push_back(std::move(c_comp));
    }

    s.cells = {std::move(mirror), std::move(diff), std::move(top)};
    return s;
}

// Independent SPICE/LVS netlist parser & flattener (completely independent of src/analog_ic_schematic.cpp)
// Used to verify exported SPICE and LVS netlists against the golden reference connectivity & params.
struct ParsedSpiceDevice {
    std::string path;
    char prefix = 0;
    std::vector<std::string> nodes;
    std::string model_or_value;
    std::map<std::string, std::string> kv;
};

struct ParsedSubckt {
    std::string name;
    std::vector<std::string> ports;
    std::vector<std::string> lines;
};

double parse_spice_len_nm(const std::string& val) {
    if (val.empty()) return 0.0;
    char last = val.back();
    if (last == 'u' || last == 'U') return std::stod(val.substr(0, val.size() - 1)) * 1000.0;
    if (last == 'n' || last == 'N') return std::stod(val.substr(0, val.size() - 1));
    return std::stod(val) * 1e9;
}

std::vector<std::string> split_ws(const std::string& line) {
    std::istringstream iss(line);
    std::vector<std::string> toks;
    std::string t;
    while (iss >> t) toks.push_back(t);
    return toks;
}

std::map<std::string, ParsedSpiceDevice> independent_flatten_netlist(
    const std::string& text, const std::string& top_cell) {
    std::map<std::string, ParsedSubckt> subckts;
    std::set<std::string> globals;
    std::istringstream iss(text);
    std::string line;
    ParsedSubckt* cur = nullptr;

    while (std::getline(iss, line)) {
        auto toks = split_ws(line);
        if (toks.empty() || toks[0].empty() || toks[0][0] == '*') continue;
        std::string kw = toks[0];
        for (char& c : kw) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (kw == ".GLOBAL") {
            for (std::size_t i = 1; i < toks.size(); ++i) globals.insert(toks[i]);
            continue;
        }
        if (kw == ".SUBCKT") {
            ParsedSubckt sc;
            sc.name = toks[1];
            for (std::size_t i = 2; i < toks.size(); ++i) sc.ports.push_back(toks[i]);
            auto [it, _] = subckts.emplace(sc.name, std::move(sc));
            cur = &it->second;
            continue;
        }
        if (kw == ".ENDS") {
            cur = nullptr;
            continue;
        }
        if (cur) cur->lines.push_back(line);
    }

    std::map<std::string, ParsedSpiceDevice> flat;
    auto expand = [&](auto& self, const std::string& cname, const std::string& prefix,
                      const std::map<std::string, std::string>& port_map) -> void {
        const auto& sc = subckts.at(cname);
        auto map_net = [&](const std::string& n) -> std::string {
            auto it = port_map.find(n);
            if (it != port_map.end()) return it->second;
            if (globals.contains(n)) return n;
            return prefix.empty() ? n : (prefix + "/" + n);
        };
        for (const auto& l : sc.lines) {
            auto toks = split_ws(l);
            if (toks.empty()) continue;
            const char pfx = static_cast<char>(std::toupper(static_cast<unsigned char>(toks[0][0])));
            if (pfx == 'X') {
                const std::string child_name = toks.back();
                const auto& child = subckts.at(child_name);
                std::map<std::string, std::string> child_map;
                for (std::size_t i = 0; i < child.ports.size(); ++i) {
                    child_map[child.ports[i]] = map_net(toks[1 + i]);
                }
                self(self, child_name, prefix + "/" + toks[0], child_map);
            } else if (pfx == 'M' || pfx == 'R' || pfx == 'C') {
                ParsedSpiceDevice d;
                d.path = prefix + "/" + toks[0];
                d.prefix = pfx;
                std::size_t node_count = (pfx == 'M') ? 4 : ((pfx == 'R') ? 3 : 2);
                for (std::size_t i = 0; i < node_count; ++i) {
                    d.nodes.push_back(map_net(toks[1 + i]));
                }
                d.model_or_value = toks[1 + node_count];
                for (std::size_t i = 2 + node_count; i < toks.size(); ++i) {
                    const auto eq = toks[i].find('=');
                    if (eq != std::string::npos) {
                        d.kv[toks[i].substr(0, eq)] = toks[i].substr(eq + 1);
                    }
                }
                flat[d.path] = std::move(d);
            }
        }
    };

    const auto& top_sc = subckts.at(top_cell);
    std::map<std::string, std::string> top_map;
    for (const auto& p : top_sc.ports) top_map[p] = p;
    expand(expand, top_cell, "", top_map);
    return flat;
}

}  // namespace

TEST_CASE("Differential pair with current mirror and hierarchical test cell round-trips cleanly",
          "[analog_ic]") {
    const auto reg = make_synth180_registry();
    const AnalogIcSchematic orig = make_ota_hierarchical_schematic();

    // 1. Canonical JSON round-trip preserves structure, terminal order, parameters, units, supplies, UIDs
    const std::string json1 = serialize_schematic_json(orig);
    const std::string rev1 = compute_revision_sha256(orig);
    REQUIRE(rev1.size() == 64);

    const ParseResult parsed = parse_schematic_json(json1);
    REQUIRE(parsed.ok);
    REQUIRE(parsed.findings.empty());
    CHECK(parsed.revision_sha256 == rev1);

    const std::string json2 = serialize_schematic_json(parsed.schematic);
    CHECK(json2 == json1);
    CHECK(compute_revision_sha256(parsed.schematic) == rev1);

    // Stable instance UIDs survive round-trip identically
    REQUIRE(parsed.schematic.cells.size() == 3);
    CHECK(parsed.schematic.cells[0].devices[0].stable_uid ==
          derive_stable_instance_uid("current_mirror", "M_REF"));
    CHECK(parsed.schematic.cells[2].subcells[0].stable_uid ==
          derive_stable_instance_uid("ota_test_cell", "X_MIRROR"));

    // 2. Pre-simulation ERC and PDK checks pass with zero findings
    NetlistExportOptions opts;
    opts.check.require_simulation_stage = true;
    opts.check.require_lvs_stage = true;

    const DualNetlistExport exp1 = export_dual_netlists(orig, reg, opts);
    const DualNetlistExport exp2 = export_dual_netlists(parsed.schematic, reg, opts);

    REQUIRE(exp1.ok);
    REQUIRE(exp1.check.valid);
    REQUIRE(exp1.check.findings.empty());
    REQUIRE(exp2.ok);

    // 3. Deterministic dual export from one single revision
    CHECK(exp1.revision_sha256 == rev1);
    CHECK(exp2.revision_sha256 == rev1);
    CHECK(exp1.spice_netlist == exp2.spice_netlist);
    CHECK(exp1.lvs_netlist == exp2.lvs_netlist);
    CHECK(exp1.spice_sha256 == exp2.spice_sha256);
    CHECK(exp1.lvs_sha256 == exp2.lvs_sha256);
    CHECK(exp1.spice_netlist.find("* Revision-SHA256: " + rev1) != std::string::npos);
    CHECK(exp1.lvs_netlist.find("* Revision-SHA256: " + rev1) != std::string::npos);

    // Simulator SPICE has .lib, .temp, sim_directives, .end; LVS has pure structural subcircuits
    CHECK(exp1.spice_netlist.find(".lib \"models/tt.spice\" tt_1v8") != std::string::npos);
    CHECK(exp1.spice_netlist.find(".temp 27") != std::string::npos);
    CHECK(exp1.spice_netlist.find(".GLOBAL VDD VSS") != std::string::npos);
    CHECK(exp1.spice_netlist.find(".op") != std::string::npos);
    CHECK(exp1.spice_netlist.find(".end\n") != std::string::npos);

    CHECK(exp1.lvs_netlist.find(".lib ") == std::string::npos);
    CHECK(exp1.lvs_netlist.find(".temp ") == std::string::npos);
    CHECK(exp1.lvs_netlist.find(".op") == std::string::npos);
    CHECK(exp1.lvs_netlist.find(".end\n") == std::string::npos);
    CHECK(exp1.lvs_netlist.find(".SUBCKT ota_test_cell INP INN OUTP OUTN IREF VDD VSS") !=
          std::string::npos);

    // 4. Independent reference connectivity & parameter comparison (both internal graph and parsed SPICE/LVS)
    ConnectivityGraph ref;
    ref.top_cell = "ota_test_cell";
    ref.top_ports = {"INP", "INN", "OUTP", "OUTN", "IREF", "VDD", "VSS"};
    auto add_ref_dev = [&](std::string path, std::string dev, std::string model,
                           std::vector<TerminalConnection> terms, double w_nm, double l_nm,
                           int nf, int m, std::map<std::string, std::string> extra = {}) {
        FlattenedDevice fd;
        fd.hierarchical_path = path;
        fd.device_name = dev;
        fd.model_name = model;
        fd.terminals = terms;
        fd.params.has_w = (w_nm > 0.0);
        fd.params.has_l = (l_nm > 0.0);
        fd.params.w_nm = w_nm;
        fd.params.l_nm = l_nm;
        fd.params.nf = nf;
        fd.params.m = m;
        fd.params.extra_params = std::move(extra);
        for (const auto& tc : fd.terminals) {
            ref.net_pins[tc.net].emplace_back(fd.hierarchical_path, tc.terminal);
        }
        ref.devices.push_back(std::move(fd));
    };

    add_ref_dev("/C_COMP", "cap_mim", "cap_mim", {{"TOP", "OUTP"}, {"BOT", "OUTN"}},
                10000.0, 10000.0, 1, 2, {{"c", "500f"}});
    add_ref_dev("/R_BIAS", "res_poly", "res_poly", {{"P", "VDD"}, {"N", "IREF"}, {"B", "VSS"}},
                1000.0, 5000.0, 1, 1, {{"r", "10k"}});
    add_ref_dev("/X_DIFF/M_INN", "nmos_1v8", "nmos_1v8",
                {{"D", "OUTP"}, {"G", "INN"}, {"S", "TAIL"}, {"B", "VSS"}}, 4500.0, 180.0, 4, 1);
    add_ref_dev("/X_DIFF/M_INP", "nmos_1v8", "nmos_1v8",
                {{"D", "OUTN"}, {"G", "INP"}, {"S", "TAIL"}, {"B", "VSS"}}, 4500.0, 180.0, 4, 1);
    add_ref_dev("/X_DIFF/M_LN", "pmos_1v8", "pmos_1v8",
                {{"D", "OUTP"}, {"G", "OUTN"}, {"S", "VDD"}, {"B", "VDD"}}, 3000.0, 360.0, 2, 1);
    add_ref_dev("/X_DIFF/M_LP", "pmos_1v8", "pmos_1v8",
                {{"D", "OUTN"}, {"G", "OUTN"}, {"S", "VDD"}, {"B", "VDD"}}, 3000.0, 360.0, 2, 1);
    add_ref_dev("/X_MIRROR/M_OUT", "nmos_1v8", "nmos_1v8",
                {{"D", "TAIL"}, {"G", "IREF"}, {"S", "VSS"}, {"B", "VSS"}}, 2500.0, 360.0, 2, 2);
    add_ref_dev("/X_MIRROR/M_REF", "nmos_1v8", "nmos_1v8",
                {{"D", "IREF"}, {"G", "IREF"}, {"S", "VSS"}, {"B", "VSS"}}, 2500.0, 360.0, 2, 1);
    for (auto& [_, pins] : ref.net_pins) std::sort(pins.begin(), pins.end());

    const ReferenceComparison cmp = compare_connectivity_and_params(exp1.connectivity, ref);
    REQUIRE(cmp.equivalent);
    CHECK(cmp.differences.empty());
    CHECK(cmp.json().find("\"equivalent\":true") != std::string::npos);

    // Independently parse BOTH exported SPICE and LVS netlists and compare every device & parameter!
    const auto parsed_spice = independent_flatten_netlist(exp1.spice_netlist, "ota_test_cell");
    const auto parsed_lvs = independent_flatten_netlist(exp1.lvs_netlist, "ota_test_cell");
    REQUIRE(parsed_spice.size() == ref.devices.size());
    REQUIRE(parsed_lvs.size() == ref.devices.size());

    for (const auto& rd : ref.devices) {
        REQUIRE(parsed_spice.contains(rd.hierarchical_path));
        REQUIRE(parsed_lvs.contains(rd.hierarchical_path));
        const auto& sd = parsed_spice.at(rd.hierarchical_path);
        const auto& ld = parsed_lvs.at(rd.hierarchical_path);
        CHECK(sd.nodes == ld.nodes);
        REQUIRE(sd.nodes.size() == rd.terminals.size());
        for (std::size_t i = 0; i < rd.terminals.size(); ++i) {
            CHECK(sd.nodes[i] == rd.terminals[i].net);
            CHECK(ld.nodes[i] == rd.terminals[i].net);
        }
        CHECK(std::abs(parse_spice_len_nm(sd.kv.at("W")) - rd.params.w_nm) < 1e-6);
        CHECK(std::abs(parse_spice_len_nm(ld.kv.at("W")) - rd.params.w_nm) < 1e-6);
        CHECK(std::abs(parse_spice_len_nm(sd.kv.at("L")) - rd.params.l_nm) < 1e-6);
        CHECK(std::abs(parse_spice_len_nm(ld.kv.at("L")) - rd.params.l_nm) < 1e-6);
        if (sd.prefix == 'M') {
            CHECK(sd.model_or_value == rd.model_name);
            CHECK(ld.model_or_value == rd.model_name);
            CHECK(std::stoi(sd.kv.at("nf")) == rd.params.nf);
            CHECK(std::stoi(ld.kv.at("nf")) == rd.params.nf);
            CHECK(std::stoi(sd.kv.at("m")) == rd.params.m);
            CHECK(std::stoi(ld.kv.at("m")) == rd.params.m);
        }
    }

    // Mutating the schematic shifts revision_sha256, spice_sha256, and lvs_sha256 in lockstep
    AnalogIcSchematic modified = orig;
    modified.cells[0].devices[1].params.m_expr.clear();
    modified.cells[0].devices[1].params.m = 4;
    const DualNetlistExport exp_mod = export_dual_netlists(modified, reg, opts);
    REQUIRE(exp_mod.ok);
    CHECK(exp_mod.revision_sha256 != exp1.revision_sha256);
    CHECK(exp_mod.spice_sha256 != exp1.spice_sha256);
    CHECK(exp_mod.lvs_sha256 != exp1.lvs_sha256);

    // Reference comparison detects parameter, terminal, missing/extra device mismatches
    const ReferenceComparison diff_cmp = compare_connectivity_and_params(exp_mod.connectivity, ref);
    CHECK_FALSE(diff_cmp.equivalent);
    CHECK_FALSE(diff_cmp.differences.empty());

    // Multi-specialization: instantiating current_mirror twice with different overrides produces
    // distinct deterministic .SUBCKT specializations with exact resolved parameters!
    AnalogIcSchematic multi = orig;
    SubcellInstance x_mir2 = multi.cells[2].subcells[0];
    x_mir2.instance_id = "X_MIRROR_AUX";
    x_mir2.stable_uid.clear();
    x_mir2.port_connections = {
        {"IREF", "IREF"}, {"IOUT", "N_BIAS"}, {"VDD", "VDD"}, {"VSS", "VSS"}};
    x_mir2.param_overrides = {{"W_MIR", "5.0"}, {"RATIO", "4"}};
    multi.cells[2].subcells.push_back(std::move(x_mir2));
    const DualNetlistExport exp_multi = export_dual_netlists(multi, reg, opts);
    REQUIRE(exp_multi.ok);
    CHECK(exp_multi.lvs_netlist.find("* Specialization-Of: current_mirror") != std::string::npos);
    CHECK(exp_multi.connectivity.devices.size() == 10);

    // Flattened SPICE and flattened LVS modes
    NetlistExportOptions flat_opts = opts;
    flat_opts.flatten_spice = true;
    flat_opts.flatten_lvs = true;
    const DualNetlistExport exp_flat = export_dual_netlists(orig, reg, flat_opts);
    REQUIRE(exp_flat.ok);
    CHECK(exp_flat.spice_netlist.find("MX_DIFF_M_INP OUTN INP TAIL VSS nmos_1v8") !=
          std::string::npos);
    CHECK(exp_flat.lvs_netlist.find("MX_DIFF_M_INP OUTN INP TAIL VSS nmos_1v8") !=
          std::string::npos);
}

TEST_CASE("Pre-simulation ERC detects floating bulk before simulation", "[analog_ic]") {
    const auto reg = make_synth180_registry();

    SECTION("Omitted bulk terminal on 4-terminal MOSFET is rejected") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        s.cells[1].devices[0].terminals.pop_back();  // Remove B from M_INP
        const DualNetlistExport exp = export_dual_netlists(s, reg);
        CHECK_FALSE(exp.ok);
        CHECK(exp.spice_netlist.empty());
        CHECK(exp.lvs_netlist.empty());
        CHECK(exp.check.has_finding(FindingCode::FloatingBulk));
        CHECK(exp.check.has_finding(FindingCode::WrongTerminalOrder));
    }

    SECTION("Empty or NC bulk terminal net is rejected") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        s.cells[1].devices[0].terminals[3].net = "";
        s.cells[1].devices[1].terminals[3].net = "NC";
        const auto chk = check_analog_ic_schematic(s, reg);
        CHECK_FALSE(chk.valid);
        CHECK(chk.has_finding(FindingCode::FloatingBulk));
    }

    SECTION("Bulk connected to an isolated/floating internal well net is rejected") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        // Tie PMOS bulk to an unanchored internal net "N_FLOAT_WELL"
        s.cells[1].devices[2].terminals[3].net = "N_FLOAT_WELL";
        s.cells[1].devices[3].terminals[3].net = "N_FLOAT_WELL";
        const DualNetlistExport exp = export_dual_netlists(s, reg);
        CHECK_FALSE(exp.ok);
        CHECK(exp.check.has_finding(FindingCode::FloatingBulk));
        CHECK(exp.check.json().find("analog_ic.floating_bulk") != std::string::npos);
    }

    SECTION("Source-tied body (S == B on internal TAIL node) is valid") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        s.cells[1].devices[0].terminals[3].net = "TAIL";
        s.cells[1].devices[1].terminals[3].net = "TAIL";
        const auto chk = check_analog_ic_schematic(s, reg);
        CHECK(chk.valid);
        CHECK_FALSE(chk.has_finding(FindingCode::FloatingBulk));
    }
}

TEST_CASE("Pre-simulation ERC detects wrong terminal order and unconnected terminals",
          "[analog_ic]") {
    const auto reg = make_synth180_registry();

    SECTION("Swapped MOSFET terminal order (G/D/S/B instead of D/G/S/B) is rejected") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        std::swap(s.cells[1].devices[0].terminals[0], s.cells[1].devices[0].terminals[1]);
        const DualNetlistExport exp = export_dual_netlists(s, reg);
        CHECK_FALSE(exp.ok);
        CHECK(exp.check.has_finding(FindingCode::WrongTerminalOrder));
        CHECK(exp.check.json().find("analog_ic.wrong_terminal_order") != std::string::npos);
    }

    SECTION("Duplicate and unknown terminals on PDK device are rejected") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        s.cells[1].devices[0].terminals[1].terminal = "D";
        s.cells[1].devices[1].terminals[2].terminal = "SRC_TYPO";
        const auto chk = check_analog_ic_schematic(s, reg);
        CHECK_FALSE(chk.valid);
        CHECK(chk.has_finding(FindingCode::WrongTerminalOrder));
    }

    SECTION("Subcell port order mismatch, port count mismatch, and empty non-bulk pin") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        std::swap(s.cells[2].subcells[1].port_connections[0],
                  s.cells[2].subcells[1].port_connections[1]);
        s.cells[2].subcells[0].port_connections.pop_back();
        s.cells[1].devices[0].terminals[0].net = "";
        s.cells[2].subcells[1].port_connections[2].net = "";
        const auto chk = check_analog_ic_schematic(s, reg);
        CHECK_FALSE(chk.valid);
        CHECK(chk.has_finding(FindingCode::WrongTerminalOrder));
        CHECK(chk.has_finding(FindingCode::HierarchyError));
        CHECK(chk.has_finding(FindingCode::UnconnectedTerminal));
    }
}

TEST_CASE("Pre-simulation ERC detects invalid dimensions, off-grid, out-of-bounds, and units",
          "[analog_ic]") {
    const auto reg = make_synth180_registry();

    SECTION("Non-positive and missing dimensions are rejected") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        s.cells[0].devices[0].params.w_expr.clear();
        s.cells[0].devices[0].params.w = 0.0;
        s.cells[0].devices[1].params.l_expr.clear();
        s.cells[0].devices[1].params.l = -0.18;
        s.cells[1].devices[0].params.w_expr.clear();
        s.cells[1].devices[0].params.w.reset();
        const auto chk = check_analog_ic_schematic(s, reg);
        CHECK_FALSE(chk.valid);
        CHECK(chk.has_finding(FindingCode::InvalidDimension));
    }

    SECTION("Off-grid and out-of-bounds dimensions vs PDK (5nm grid, 180nm min L) are rejected") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        // 0.503 um = 503 nm -> off 5 nm PDK manufacturing/PCell grid
        s.cells[0].devices[0].params.w_expr.clear();
        s.cells[0].devices[0].params.w = 0.503;
        // 0.120 um = 120 nm -> below 180 nm poly min_width_nm
        s.cells[0].devices[1].params.l_expr.clear();
        s.cells[0].devices[1].params.l = 0.120;
        // 20000 um = 20 mm -> exceeds default 10 mm IC sanity cap
        s.cells[1].devices[0].params.w_expr.clear();
        s.cells[1].devices[0].params.w = 20000.0;
        const auto chk = check_analog_ic_schematic(s, reg);
        CHECK_FALSE(chk.valid);
        CHECK(chk.has_finding(FindingCode::InvalidDimension));
        int dim_count = 0;
        for (const auto& f : chk.findings) {
            if (f.code == FindingCode::InvalidDimension) ++dim_count;
        }
        CHECK(dim_count >= 3);
    }

    SECTION("Invalid fingers (nf) and multiplicity (m) are rejected") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        s.cells[0].devices[0].params.nf_expr.clear();
        s.cells[0].devices[0].params.nf = 0;
        s.cells[0].devices[1].params.m_expr = "2.5";
        s.cells[1].devices[0].params.m = -1;
        const auto chk = check_analog_ic_schematic(s, reg);
        CHECK_FALSE(chk.valid);
        CHECK(chk.has_finding(FindingCode::InvalidDimension));
    }

    SECTION("Invalid units (mil/in) rejected while nm and dbu units convert cleanly") {
        AnalogIcSchematic bad = make_ota_hierarchical_schematic();
        bad.length_unit = "mil";
        bad.cells[0].devices[0].params.unit = "in";
        const auto bad_chk = check_analog_ic_schematic(bad, reg);
        CHECK_FALSE(bad_chk.valid);
        CHECK(bad_chk.has_finding(FindingCode::InvalidUnit));

        // Per-device unit overrides in nm and dbu produce exact equivalent nanometre dimensions
        AnalogIcSchematic mixed = make_ota_hierarchical_schematic();
        mixed.cells[0].devices[0].params.unit = "nm";
        mixed.cells[0].devices[0].params.w_expr.clear();
        mixed.cells[0].devices[0].params.w = 2500.0;
        mixed.cells[0].devices[0].params.l_expr.clear();
        mixed.cells[0].devices[0].params.l = 360.0;

        mixed.cells[0].devices[1].params.unit = "dbu";
        mixed.cells[0].devices[1].params.w_expr.clear();
        mixed.cells[0].devices[1].params.w = 2500.0;  // 2500 dbu @ 1000 dbu/um = 2500 nm
        mixed.cells[0].devices[1].params.l_expr.clear();
        mixed.cells[0].devices[1].params.l = 360.0;

        const DualNetlistExport exp = export_dual_netlists(mixed, reg);
        REQUIRE(exp.ok);
        CHECK(exp.spice_netlist.find("W=2500n L=360n") != std::string::npos);
        for (const auto& fd : exp.connectivity.devices) {
            if (fd.hierarchical_path == "/X_MIRROR/M_REF" ||
                fd.hierarchical_path == "/X_MIRROR/M_OUT") {
                CHECK(std::abs(fd.params.w_nm - 2500.0) < 1e-6);
                CHECK(std::abs(fd.params.l_nm - 360.0) < 1e-6);
            }
        }
    }
}

TEST_CASE("Pre-simulation ERC detects missing models, unknown devices, and PDK redaction",
          "[analog_ic]") {
    const auto reg = make_synth180_registry();

    SECTION("Unknown PDK device and missing SPICE model in corner are rejected") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        s.cells[0].devices[0].device_name = "nmos_5v_hv";
        s.cells[0].devices[1].model_override = "nmos_nonexistent_model";
        const DualNetlistExport exp = export_dual_netlists(s, reg);
        CHECK_FALSE(exp.ok);
        CHECK(exp.check.has_finding(FindingCode::UnknownDevice));
        CHECK(exp.check.has_finding(FindingCode::MissingModel));
    }

    SECTION("Unknown corner name and unregistered PDK are rejected") {
        AnalogIcSchematic s1 = make_ota_hierarchical_schematic();
        s1.model_corner = "sf";
        const auto c1 = check_analog_ic_schematic(s1, reg);
        CHECK_FALSE(c1.valid);
        CHECK(c1.has_finding(FindingCode::MissingModel));

        AnalogIcSchematic s2 = make_ota_hierarchical_schematic();
        s2.pdk_id = "unregistered-pdk-999";
        const auto c2 = check_analog_ic_schematic(s2, reg);
        CHECK_FALSE(c2.valid);
        CHECK(c2.has_finding(FindingCode::PdkUnavailable));
    }

    SECTION("Restricted NDA PDK redacts kit identity and model paths in exports and reports") {
        TempDir tmp("restricted_pdk");
        const std::string dev_json =
            "{\"devices\":[{\"name\":\"nmos_sec\",\"type\":\"mosfet_n\",\"terminals\":[\"D\",\"G\",\"S\",\"B\"]}]}\n";
        const std::string sym_txt = "SYM nmos_sec D G S B\n";
        const std::string mod_txt = ".lib tt_sec\n.model nmos_sec nmos (level=1 vto=0.4)\n.endl tt_sec\n";
        tmp.write("vault/CANARY_DEVS.json", dev_json);
        tmp.write("vault/CANARY_SYMS.sym", sym_txt);
        tmp.write("vault/CANARY_TT.spice", mod_txt);

        std::ostringstream man;
        man << "{\n"
            << "  \"schema\": \"kr.pdk.v1\",\n"
            << "  \"pdk_id\": \"CANARY_NDA_PDK\",\n"
            << "  \"foundry\": \"CANARY_FOUNDRY\",\n"
            << "  \"process\": \"CANARY_PROC\",\n"
            << "  \"revision\": \"1.0.0\",\n"
            << "  \"metal_stack\": \"1P5M\",\n"
            << "  \"permitted_use\": \"nda_restricted\",\n"
            << "  \"confidentiality\": \"restricted_foundry\",\n"
            << "  \"local_only\": true,\n"
            << "  \"grid\": {\"length_unit\": \"nm\", \"manufacturing_grid\": 5, \"dbu_per_um\": 1000},\n"
            << "  \"assets\": [\n"
            << "    {\"id\": \"a_dev\", \"kind\": \"device_library\", \"path\": \"vault/CANARY_DEVS.json\", \"sha256\": \""
            << kr::input_sha256(dev_json) << "\", \"confidentiality\": \"restricted_foundry\"},\n"
            << "    {\"id\": \"a_sym\", \"kind\": \"symbol_library\", \"path\": \"vault/CANARY_SYMS.sym\", \"sha256\": \""
            << kr::input_sha256(sym_txt) << "\", \"confidentiality\": \"restricted_foundry\"},\n"
            << "    {\"id\": \"a_mod\", \"kind\": \"model_card\", \"path\": \"vault/CANARY_TT.spice\", \"sha256\": \""
            << kr::input_sha256(mod_txt) << "\", \"confidentiality\": \"restricted_foundry\"}\n"
            << "  ],\n"
            << "  \"device_libraries\": [{\"name\": \"lib_sec\", \"asset_id\": \"a_dev\", \"devices\": [\"nmos_sec\"]}],\n"
            << "  \"symbols\": [{\"device\": \"nmos_sec\", \"symbol_name\": \"sym_sec\", \"asset_id\": \"a_sym\", \"pins\": [\"D\", \"G\", \"S\", \"B\"]}],\n"
            << "  \"model_corners\": [{\"name\": \"tt\", \"section\": \"tt_sec\", \"asset_id\": \"a_mod\", \"simulator\": \"ngspice\"}],\n"
            << "  \"layer_purposes\": [{\"name\": \"poly\", \"purpose\": \"drawing\", \"gds_layer\": 10, \"gds_datatype\": 0, \"min_width_nm\": 180}],\n"
            << "  \"supported_tools\": [{\"tool\": \"ngspice\", \"min_version\": \"40.0.0\", \"stages\": [\"simulation\"], \"authorized\": true}]\n"
            << "}\n";
        const fs::path man_path = tmp.write("pdk_manifest.json", man.str());

        kr::pdk::PdkRegistry sec_reg;
        REQUIRE(sec_reg.register_pdk(man_path).valid);

        AnalogIcSchematic sch;
        sch.name = "nda_test";
        sch.pdk_id = "CANARY_NDA_PDK";
        sch.model_corner = "tt";
        sch.length_unit = "nm";
        sch.top_cell = "top_nb";
        sch.supplies = {{"VDD", "power", 1.8, true}, {"VSS", "ground", 0.0, true}};
        SchematicCell top;
        top.name = "top_nb";
        DeviceInstance m1;
        m1.instance_id = "M1";
        m1.device_name = "nmos_sec";
        m1.terminals = {{"D", "VDD"}, {"G", "VDD"}, {"S", "VSS"}, {"B", "VSS"}};
        m1.params.w = 1000.0;
        m1.params.l = 180.0;
        top.devices.push_back(std::move(m1));
        sch.cells.push_back(std::move(top));

        const DualNetlistExport exp = export_dual_netlists(sch, sec_reg);
        REQUIRE(exp.ok);
        CHECK(exp.redacted);
        CHECK(exp.json().find("CANARY_") == std::string::npos);
        CHECK(exp.spice_netlist.find("CANARY_") == std::string::npos);
        CHECK(exp.spice_netlist.find("vault/") == std::string::npos);
        CHECK(exp.spice_netlist.find("[REDACTED-PDK-MODEL]") != std::string::npos);
        CHECK(exp.lvs_netlist.find("CANARY_") == std::string::npos);

        // Requesting LVS stage on partial kit without LVS deck reports PdkUnavailable
        CheckOptions lvs_req;
        lvs_req.require_lvs_stage = true;
        const auto lvs_chk = check_analog_ic_schematic(sch, sec_reg, lvs_req);
        CHECK_FALSE(lvs_chk.valid);
        CHECK(lvs_chk.has_finding(FindingCode::PdkUnavailable));
    }
}

TEST_CASE("Hierarchical parameter expressions, hierarchy errors, strict JSON, and CLI hook",
          "[analog_ic]") {
    const auto reg = make_synth180_registry();

    SECTION("Undefined, cyclic, malformed, and divide-by-zero parameter expressions are caught") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        s.global_params["CYC_A"] = "${CYC_B}";
        s.global_params["CYC_B"] = "${CYC_A}";
        s.cells[0].devices[0].params.w_expr = "${MISSING_PARAM}";
        s.cells[0].devices[1].params.l_expr = "${CYC_A}";
        s.cells[1].devices[0].params.w_expr = "4.0 / (2.0 - 2.0)";
        s.cells[1].devices[1].params.nf_expr = "(1 + 2";
        s.cells[2].devices[0].params.extra_params["r"] = "${UNDEF_R}";
        s.cells[2].subcells[0].param_overrides["W_MIR"] = "${UNDEF_OVR}";

        const auto chk = check_analog_ic_schematic(s, reg);
        CHECK_FALSE(chk.valid);
        CHECK(chk.has_finding(FindingCode::InvalidParameter));
    }

    SECTION("Hierarchy cycles, unknown subcells, duplicate IDs, and missing top_cell are caught") {
        AnalogIcSchematic cyc = make_ota_hierarchical_schematic();
        SubcellInstance back;
        back.instance_id = "X_BACK";
        back.cell_name = "ota_test_cell";
        back.port_connections = {
            {"INP", "IREF"}, {"INN", "IREF"}, {"OUTP", "IOUT"}, {"OUTN", "IOUT"},
            {"IREF", "IREF"}, {"VDD", "VDD"}, {"VSS", "VSS"}};
        cyc.cells[0].subcells.push_back(std::move(back));
        const auto c_cyc = check_analog_ic_schematic(cyc, reg);
        CHECK_FALSE(c_cyc.valid);
        CHECK(c_cyc.has_finding(FindingCode::HierarchyError));

        AnalogIcSchematic dup = make_ota_hierarchical_schematic();
        dup.supplies.push_back({"VDD", "power", 1.8, true});
        dup.cells.push_back(dup.cells[0]);
        dup.cells[1].ports.push_back("INP");
        dup.cells[1].devices.push_back(dup.cells[1].devices[0]);
        SubcellInstance unk;
        unk.instance_id = "X_UNK";
        unk.cell_name = "does_not_exist";
        dup.cells[2].subcells.push_back(std::move(unk));
        const auto c_dup = check_analog_ic_schematic(dup, reg);
        CHECK_FALSE(c_dup.valid);
        CHECK(c_dup.has_finding(FindingCode::HierarchyError));

        AnalogIcSchematic no_top = make_ota_hierarchical_schematic();
        no_top.top_cell = "missing_top";
        CHECK(check_analog_ic_schematic(no_top, reg).has_finding(FindingCode::HierarchyError));
    }

    SECTION("Strict JSON parser rejects malformed inputs, unknown fields, and remote PDK URIs") {
        CHECK_FALSE(parse_schematic_json("{bad json").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v99\"}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"rogue\":1}").ok);
        CHECK_FALSE(parse_schematic_json(
            "{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\","
            "\"cells\":[{\"name\":\"t\",\"devices\":[{\"instance_id\":\"M1\",\"device_name\":\"nmos\","
            "\"terminals\":[],\"params\":{\"nf\":2.5}}]}]}").ok);
        CHECK_FALSE(read_schematic_file("/nonexistent/kr_missing_analog_ic.json").ok);

        // Remote pdk_manifest URI is rejected offline with zero network calls
        TempDir tmp("remote_pdk_uri");
        AnalogIcSchematic remote = make_ota_hierarchical_schematic();
        remote.pdk_manifest = "https://foundry.example.invalid/pdk_manifest.json";
        const fs::path p = tmp.write("remote_sch.json", serialize_schematic_json(remote));
        const auto exp = check_and_export_schematic_file(p);
        CHECK_FALSE(exp.ok);
        CHECK(exp.check.has_finding(FindingCode::PdkUnavailable));
    }

    SECTION("CLI --check-analog-schematic validates local file offline and returns proper exit codes") {
        TempDir tmp("cli_test");
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        // Relative local path from temp dir to fixture pdk_manifest.json
        s.pdk_manifest = fs::relative(synth180_manifest(), tmp.path).generic_string();
        const fs::path sch_file = tmp.write("ota.json", serialize_schematic_json(s));

        std::ostringstream out, err;
        const int rc_ok = kr::run_cli({"--check-analog-schematic", sch_file.string()}, out, err);
        CHECK(rc_ok == kr::kExitOk);
        CHECK(out.str().find("\"ok\":true") != std::string::npos);
        CHECK(out.str().find("\"schema\":\"kr.analog-ic-export.v1\"") != std::string::npos);

        // Failing schematic returns kExitDrcFailed
        s.cells[1].devices[0].terminals[3].net = "";  // floating bulk
        const fs::path bad_file = tmp.write("ota_bad.json", serialize_schematic_json(s));
        std::ostringstream out2, err2;
        const int rc_fail = kr::run_cli({"--check-analog-schematic", bad_file.string()}, out2, err2);
        CHECK(rc_fail == kr::kExitDrcFailed);
        CHECK(out2.str().find("analog_ic.floating_bulk") != std::string::npos);

        // Usage error when missing argument
        std::ostringstream out3, err3;
        const int rc_usage = kr::run_cli({"--check-analog-schematic"}, out3, err3);
        CHECK(rc_usage == kr::kExitUsage);
    }

    SECTION("Enum labels and parsers round-trip all values") {
        for (LengthUnit u : {LengthUnit::Nm, LengthUnit::Um, LengthUnit::Dbu}) {
            CHECK(parse_length_unit(length_unit_label(u)) == u);
        }
        CHECK_FALSE(parse_length_unit("mm").has_value());

        for (DeviceCategory c : {DeviceCategory::MosfetN, DeviceCategory::MosfetP,
                                 DeviceCategory::Resistor, DeviceCategory::Capacitor,
                                 DeviceCategory::Inductor, DeviceCategory::Diode,
                                 DeviceCategory::BjtNpn, DeviceCategory::BjtPnp,
                                 DeviceCategory::Subcircuit}) {
            CHECK(parse_device_category(device_category_label(c)) == c);
        }
        CHECK_FALSE(parse_device_category("unknown").has_value());

        CHECK(std::string(finding_severity_label(FindingSeverity::Error)) == "error");
        CHECK(std::string(finding_severity_label(FindingSeverity::Warning)) == "warning");
        for (FindingCode fc : {FindingCode::SchemaInvalid, FindingCode::PdkUnavailable,
                               FindingCode::UnknownDevice, FindingCode::MissingModel,
                               FindingCode::WrongTerminalOrder, FindingCode::FloatingBulk,
                               FindingCode::UnconnectedTerminal, FindingCode::InvalidDimension,
                               FindingCode::InvalidUnit, FindingCode::InvalidParameter,
                               FindingCode::HierarchyError}) {
            CHECK(std::string(finding_code_name(fc)).starts_with("analog_ic."));
        }
    }
}

TEST_CASE("Comprehensive coverage of expressions, device categories, reference diffs, and strict parser",
          "[analog_ic]") {
    const auto reg = make_synth180_registry();

    SECTION("Expression evaluator covers arithmetic, unary signs, scientific notation, and errors") {
        AnalogIcSchematic s = make_ota_hierarchical_schematic();
        // Valid expressions: unary +, subtraction, division, scientific notation, extra_params on MOSFET/R/C
        s.global_params["EX_A"] = "1.0e1";
        s.cells[0].devices[0].params.w_expr = "+(${EX_A} - 2.0) / 4.0";  // 2.0 um
        s.cells[0].devices[0].params.l_expr = "0.18e0 * 2.0";           // 0.36 um
        s.cells[0].devices[0].params.extra_params = {{"ad", "0.5p"}, {"as", "0.5p"}};
        s.cells[2].devices[0].params.extra_params["tc1"] = "1e-3";
        s.cells[2].devices[1].params.extra_params["tc1"] = "2e-4";
        // JSON escape characters in schematic name
        s.name = "esc \" \\ \b \f \n \r \t \x07";
        const std::string j = serialize_schematic_json(s);
        CHECK(j.find("\\u0007") != std::string::npos);
        const auto rt = parse_schematic_json(j);
        REQUIRE(rt.ok);
        const auto exp = export_dual_netlists(rt.schematic, reg);
        REQUIRE(exp.ok);
        CHECK(exp.spice_netlist.find("ad=0.5p as=0.5p") != std::string::npos);
        CHECK(exp.spice_netlist.find("tc1=1e-3") != std::string::npos);
        CHECK(exp.spice_netlist.find("tc1=2e-4") != std::string::npos);

        // Expression error paths: unary negative, trailing token, empty expr, bad token,
        // unterminated ${, bad param name, cyclic plain param
        AnalogIcSchematic bad = make_ota_hierarchical_schematic();
        bad.global_params["P_CYC1"] = "${P_CYC2}";
        bad.global_params["P_CYC2"] = "${P_CYC1}";
        bad.cells[0].devices[0].params.w_expr = "-2.0";             // negative after unary minus
        bad.cells[0].devices[1].params.w_expr = "2.0 3.0";          // trailing token
        bad.cells[1].devices[0].params.w_expr = "   ";              // empty expression
        bad.cells[1].devices[1].params.w_expr = "abc";              // expected number
        bad.cells[1].devices[2].params.w_expr = "${UNTERM";         // unterminated
        bad.cells[1].devices[3].params.w_expr = "${123BAD}";        // malformed param name
        bad.cells[2].devices[0].params.extra_params["r"] = "${P_CYC1}";
        bad.cells[2].devices[1].params.extra_params["c"] = "${UNTERM";
        bad.cells[2].subcells[0].param_overrides["W_MIR"] = "${123BAD}";
        const auto chk = check_analog_ic_schematic(bad, reg);
        CHECK_FALSE(chk.valid);
        CHECK(chk.has_finding(FindingCode::InvalidParameter));
        CHECK(chk.has_finding(FindingCode::InvalidDimension));
    }

    SECTION("Custom PDK exercises BJT/diode/inductor/subckt cards, explicit bounds, and empty top_ports") {
        TempDir tmp("multi_cat_pdk");
        const std::string dev_json =
            "{\n"
            "  \"devices\": [\n"
            "    {\"name\": \"npn_1\", \"type\": \"bjt_npn\", \"terminals\": [\"C\", \"B\", \"E\"], \"min_w_nm\": 200, \"max_w_nm\": 5000, \"min_l_nm\": 200, \"max_l_nm\": 5000},\n"
            "    {\"name\": \"dio_1\", \"type\": \"diode\", \"terminals\": [\"A\", \"K\"]},\n"
            "    {\"name\": \"ind_1\", \"type\": \"inductor\", \"terminals\": [\"P\", \"N\"]},\n"
            "    {\"name\": \"sub_blk\", \"type\": \"subcircuit\", \"terminals\": [\"IN\", \"OUT\"]},\n"
            "    {\"name\": \"res_mod\", \"type\": \"resistor\", \"terminals\": [\"P\", \"N\"]},\n"
            "    {\"name\": \"cap_mod\", \"type\": \"capacitor\", \"terminals\": [\"P\", \"N\"]},\n"
            "    {\"name\": \"nmos_infer\"},\n"
            "    {\"name\": \"pmos_infer\"},\n"
            "    {\"name\": \"res_infer\"},\n"
            "    {\"name\": \"cap_infer\"}\n"
            "  ]\n"
            "}\n";
        const std::string sym_txt = "SYM\n";
        const std::string mod_txt =
            "  * indented comment\n"
            ".lib tt_mc\n"
            ".model npn_1 npn (bf=100)\n"
            ".model dio_1 d (is=1e-14)\n"
            ".model res_mod r (rsh=100)\n"
            ".model cap_mod c (cj=1e-3)\n"
            ".model nmos_infer nmos (level=1)\n"
            ".model pmos_infer pmos (level=1)\n"
            ".subckt sub_blk in out\n"
            "R1 in out 1k\n"
            ".ends sub_blk\n"
            ".endl tt_mc\n";
        tmp.write("devs.json", dev_json);
        tmp.write("syms.sym", sym_txt);
        tmp.write("tt.spice", mod_txt);

        std::ostringstream man;
        man << "{\n"
            << "  \"schema\": \"kr.pdk.v1\", \"pdk_id\": \"mc-pdk\", \"foundry\": \"F\", \"process\": \"P\",\n"
            << "  \"revision\": \"1.0\", \"metal_stack\": \"1P5M\", \"permitted_use\": \"redistributable\",\n"
            << "  \"confidentiality\": \"public\", \"local_only\": true,\n"
            << "  \"grid\": {\"length_unit\": \"nm\", \"manufacturing_grid\": 5, \"dbu_per_um\": 1000},\n"
            << "  \"assets\": [\n"
            << "    {\"id\": \"a_d\", \"kind\": \"device_library\", \"path\": \"devs.json\", \"sha256\": \"" << kr::input_sha256(dev_json) << "\"},\n"
            << "    {\"id\": \"a_s\", \"kind\": \"symbol_library\", \"path\": \"syms.sym\", \"sha256\": \"" << kr::input_sha256(sym_txt) << "\"},\n"
            << "    {\"id\": \"a_m\", \"kind\": \"model_card\", \"path\": \"tt.spice\", \"sha256\": \"" << kr::input_sha256(mod_txt) << "\"}\n"
            << "  ],\n"
            << "  \"device_libraries\": [{\"name\": \"dl\", \"asset_id\": \"a_d\", \"devices\": [\"npn_1\", \"dio_1\", \"ind_1\", \"sub_blk\", \"res_mod\", \"cap_mod\", \"nmos_infer\", \"pmos_infer\", \"res_infer\", \"cap_infer\"]}],\n"
            << "  \"symbols\": [\n"
            << "    {\"device\": \"npn_1\", \"symbol_name\": \"s1\", \"asset_id\": \"a_s\", \"pins\": [\"C\", \"B\", \"E\"]},\n"
            << "    {\"device\": \"dio_1\", \"symbol_name\": \"s2\", \"asset_id\": \"a_s\", \"pins\": [\"A\", \"K\"]},\n"
            << "    {\"device\": \"ind_1\", \"symbol_name\": \"s3\", \"asset_id\": \"a_s\", \"pins\": [\"P\", \"N\"]},\n"
            << "    {\"device\": \"sub_blk\", \"symbol_name\": \"s4\", \"asset_id\": \"a_s\", \"pins\": [\"IN\", \"OUT\"]},\n"
            << "    {\"device\": \"res_mod\", \"symbol_name\": \"s5\", \"asset_id\": \"a_s\", \"pins\": [\"P\", \"N\"]},\n"
            << "    {\"device\": \"cap_mod\", \"symbol_name\": \"s6\", \"asset_id\": \"a_s\", \"pins\": [\"P\", \"N\"]},\n"
            << "    {\"device\": \"nmos_infer\", \"symbol_name\": \"s7\", \"asset_id\": \"a_s\", \"pins\": [\"D\", \"G\", \"S\", \"B\"]},\n"
            << "    {\"device\": \"pmos_infer\", \"symbol_name\": \"s8\", \"asset_id\": \"a_s\", \"pins\": [\"D\", \"G\", \"S\", \"B\"]},\n"
            << "    {\"device\": \"res_infer\", \"symbol_name\": \"s9\", \"asset_id\": \"a_s\", \"pins\": [\"P\", \"N\"]},\n"
            << "    {\"device\": \"cap_infer\", \"symbol_name\": \"s10\", \"asset_id\": \"a_s\", \"pins\": [\"P\", \"N\"]}\n"
            << "  ],\n"
            << "  \"model_corners\": [{\"name\": \"tt\", \"section\": \"tt_mc\", \"asset_id\": \"a_m\", \"simulator\": \"ngspice\"}],\n"
            << "  \"supported_tools\": [{\"tool\": \"ngspice\", \"min_version\": \"40.0.0\", \"stages\": [\"simulation\"], \"authorized\": true}]\n"
            << "}\n";
        const fs::path man_path = tmp.write("pdk_manifest.json", man.str());

        kr::pdk::PdkRegistry mc_reg;
        REQUIRE(mc_reg.register_pdk(man_path).valid);

        AnalogIcSchematic sch;
        sch.name = "multi_cat_tb";
        sch.pdk_id = "mc-pdk";
        sch.model_corner = "tt";
        sch.length_unit = "nm";
        sch.top_cell = "tb_top";  // Empty top_ports to test direct top-level SPICE emission
        sch.supplies = {{"VDD", "power", 1.8, true}, {"VSS", "ground", 0.0, true}};

        SchematicCell leaf;
        leaf.name = "leaf_blk";
        leaf.ports = {"A", "B"};
        {
            DeviceInstance d;
            d.instance_id = "D1";
            d.device_name = "dio_1";
            d.terminals = {{"A", "A"}, {"K", "B"}};
            d.params.w = 500.0;
            d.params.l = 500.0;
            d.params.nf = 2;
            d.params.m = 2;
            d.params.extra_params = {{"area", "1"}};
            leaf.devices.push_back(std::move(d));
        }

        SchematicCell top;
        top.name = "tb_top";
        {
            DeviceInstance q;
            q.instance_id = "Q1";
            q.device_name = "npn_1";
            q.terminals = {{"C", "VDD"}, {"B", "VDD"}, {"E", "VSS"}};
            q.params.w = 1000.0;
            q.params.l = 1000.0;
            top.devices.push_back(std::move(q));

            DeviceInstance l;
            l.instance_id = "L1";
            l.device_name = "ind_1";
            l.terminals = {{"P", "VDD"}, {"N", "VSS"}};
            l.params.extra_params = {{"l", "5n"}};
            top.devices.push_back(std::move(l));

            DeviceInstance x;
            x.instance_id = "U1";
            x.device_name = "sub_blk";
            x.terminals = {{"IN", "VDD"}, {"OUT", "VSS"}};
            top.devices.push_back(std::move(x));

            DeviceInstance rm;
            rm.instance_id = "R1";
            rm.device_name = "res_mod";
            rm.terminals = {{"P", "VDD"}, {"N", "VSS"}};
            rm.params.m = 2;
            top.devices.push_back(std::move(rm));

            DeviceInstance cm;
            cm.instance_id = "C1";
            cm.device_name = "cap_mod";
            cm.terminals = {{"P", "VDD"}, {"N", "VSS"}};
            top.devices.push_back(std::move(cm));

            SubcellInstance sc;
            sc.instance_id = "X_LEAF";
            sc.cell_name = "leaf_blk";
            sc.port_connections = {{"A", "VDD"}, {"B", "VSS"}};
            top.subcells.push_back(std::move(sc));
        }
        sch.cells = {std::move(leaf), std::move(top)};

        const auto exp = export_dual_netlists(sch, mc_reg);
        REQUIRE(exp.ok);
        CHECK(exp.spice_netlist.find("Q1 VDD VDD VSS npn_1") != std::string::npos);
        CHECK(exp.spice_netlist.find("L1 VDD VSS ind_1") != std::string::npos);
        CHECK(exp.spice_netlist.find("XU1 VDD VSS sub_blk") != std::string::npos);
        CHECK(exp.spice_netlist.find("R1 VDD VSS res_mod m=2") != std::string::npos);
        CHECK(exp.spice_netlist.find("C1 VDD VSS cap_mod") != std::string::npos);
        CHECK(exp.spice_netlist.find("X_LEAF VDD VSS leaf_blk") != std::string::npos);
        CHECK(exp.spice_netlist.find("D1 A B dio_1 W=500n L=500n nf=2 m=2 area=1") !=
              std::string::npos);
    }

    SECTION("compare_connectivity_and_params reports every category of difference") {
        const auto base = export_dual_netlists(make_ota_hierarchical_schematic(), reg);
        REQUIRE(base.ok);

        ConnectivityGraph bad = base.connectivity;
        bad.top_cell = "other_top";
        bad.top_ports.pop_back();
        // Mutate device 0 (remove it so it's missing), add an extra device, and mutate fields on others
        const FlattenedDevice extra = bad.devices.front();
        bad.devices.erase(bad.devices.begin());
        FlattenedDevice ghost = extra;
        ghost.hierarchical_path = "/GHOST";
        bad.devices.push_back(ghost);
        bad.devices[0].device_name = "wrong_dev";
        bad.devices[0].model_name = "wrong_mod";
        bad.devices[0].terminals.pop_back();
        bad.devices[1].terminals[0].net = "WRONG_NET";
        bad.devices[1].params.w_nm += 500.0;
        bad.devices[1].params.l_nm += 50.0;
        bad.devices[1].params.nf += 1;
        bad.devices[1].params.extra_params["k"] = "v";
        bad.net_pins["EXTRA_NET"] = {{"/GHOST", "D"}};

        const auto cmp = compare_connectivity_and_params(bad, base.connectivity);
        CHECK_FALSE(cmp.equivalent);
        CHECK(cmp.differences.size() >= 10);
        CHECK(cmp.json().find("\"equivalent\":false") != std::string::npos);
    }

    SECTION("Schema, structural, and strict JSON error branches") {
        AnalogIcSchematic bad;
        bad.schema = "bad.v0";
        bad.pdk_id = "";
        bad.top_cell = "";
        bad.supplies = {
            {"bad name!", "power", 1.8, true},
            {"VDD", "unknown_role", std::numeric_limits<double>::quiet_NaN(), true},
        };
        SchematicCell bad_cell;
        bad_cell.name = "bad cell!";
        bad.cells.push_back(bad_cell);
        SchematicCell c2;
        c2.name = "good_cell";
        c2.ports = {"bad port!"};
        DeviceInstance bad_dev;
        bad_dev.instance_id = "bad dev!";
        c2.devices.push_back(bad_dev);
        SubcellInstance bad_sub;
        bad_sub.instance_id = "bad sub!";
        c2.subcells.push_back(bad_sub);
        bad.cells.push_back(c2);
        const auto chk = check_analog_ic_schematic(bad, reg);
        CHECK_FALSE(chk.valid);
        CHECK(chk.has_finding(FindingCode::SchemaInvalid));
        CHECK(chk.has_finding(FindingCode::PdkUnavailable));
        CHECK(chk.has_finding(FindingCode::HierarchyError));

        // Strict JSON parser type-error branches
        CHECK_FALSE(parse_schematic_json("[]").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":1}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"name\":1,\"top_cell\":\"t\",\"cells\":[]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"global_params\":1,\"cells\":[]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"global_params\":{\"x\":true},\"cells\":[]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"supplies\":1,\"cells\":[]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"supplies\":[{\"name\":\"VDD\",\"nominal_v\":\"x\"}],\"cells\":[]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"supplies\":[{\"name\":\"VDD\",\"global\":\"y\"}],\"cells\":[]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"cells\":1}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"cells\":[{\"name\":\"t\",\"ports\":1}]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"cells\":[{\"name\":\"t\",\"local_nets\":1}]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"cells\":[{\"name\":\"t\",\"devices\":1}]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"cells\":[{\"name\":\"t\",\"subcells\":1}]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"cells\":[],\"sim_directives\":1}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"cells\":[{\"name\":\"t\",\"devices\":[{\"instance_id\":\"M1\",\"device_name\":\"n\",\"terminals\":[],\"params\":{\"w\":true}}]}]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"cells\":[{\"name\":\"t\",\"devices\":[{\"instance_id\":\"M1\",\"device_name\":\"n\",\"terminals\":[],\"params\":{\"l\":true}}]}]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"cells\":[{\"name\":\"t\",\"devices\":[{\"instance_id\":\"M1\",\"device_name\":\"n\",\"terminals\":[],\"params\":{\"m\":2.5}}]}]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"cells\":[{\"name\":\"t\",\"devices\":[{\"instance_id\":\"M1\",\"device_name\":\"n\",\"terminals\":[],\"x_um\":\"bad\"}]}]}").ok);
        CHECK_FALSE(parse_schematic_json("{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\",\"cells\":[{\"name\":\"t\",\"devices\":[{\"instance_id\":\"M1\",\"device_name\":\"n\",\"terminals\":[],\"y_um\":\"bad\"}]}]}").ok);
        // Numeric values in global_params are accepted and stringified
        const auto num_param = parse_schematic_json(
            "{\"schema\":\"kr.analog-ic-schematic.v1\",\"pdk_id\":\"a\",\"top_cell\":\"t\","
            "\"global_params\":{\"N\":4,\"W\":2.5},\"cells\":[{\"name\":\"t\"}]}");
        REQUIRE(num_param.ok);
        CHECK(num_param.schematic.global_params.at("N") == "4");
        CHECK(num_param.schematic.global_params.at("W") == "2.5");

        // Directory path and colon-scheme remote URI rejected cleanly
        TempDir dir("dir_test");
        CHECK_FALSE(read_schematic_file(dir.path).ok);
        CHECK_FALSE(check_and_export_schematic_file(dir.path / "missing.json").ok);
        AnalogIcSchematic colon_uri = make_ota_hierarchical_schematic();
        colon_uri.pdk_manifest = "file:pdk_manifest.json";
        const fs::path cp = dir.write("colon.json", serialize_schematic_json(colon_uri));
        CHECK(check_and_export_schematic_file(cp).check.has_finding(FindingCode::PdkUnavailable));
    }
}
