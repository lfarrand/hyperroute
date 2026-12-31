// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/spice_sim.hpp"
#include "kr/external_spice_adapter.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <random>
#include <sstream>

namespace {
namespace fs = std::filesystem;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

std::string variable(const char* key) {
#ifdef _WIN32
    std::size_t n{};
    getenv_s(&n, nullptr, 0, key);
    if (!n) return {};
    std::vector<char> buffer(n);
    getenv_s(&n, buffer.data(), n, key);
    return buffer.data();
#else
    const auto* value = std::getenv(key);
    return value ? value : "";
#endif
}

struct Environment {
    const char* key;
    std::string original;
    void set(const std::string& value) const {
#ifdef _WIN32
        _putenv_s(key, value.c_str());
#else
        if (value.empty()) unsetenv(key);
        else setenv(key, value.c_str(), 1);
#endif
    }
    Environment(const char* name, const std::string& value) : key(name), original(variable(name)) { set(value); }
    ~Environment() { set(original); }
};

struct TemporaryRoot {
    fs::path path = fs::temp_directory_path()/("kr-637 " + std::to_string(std::random_device{}()));
    TemporaryRoot() { REQUIRE(fs::create_directory(path)); }
    ~TemporaryRoot() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

std::string fixture(const std::string& name) {
    std::ifstream input(fs::path(KR_SOURCE_DIR)/"tests"/"fixtures"/"item637"/name);
    REQUIRE(input.good());
    std::ostringstream data;
    data << input.rdbuf();
    return data.str();
}

kr::SpiceOptions xyce() {
    kr::SpiceOptions settings;
    settings.engine = "xyce";
    return settings;
}

void round_trip(bool live, bool with_ngspice) {
    for (const std::string name : {"amp", "pdn", "rc", "pair"}) {
        CAPTURE(name);
        auto settings = xyce();
        if (name == "pair") {
            settings.pex = fixture("pair.spice");
            settings.max_points = 50;
        }
        const auto deck = fixture(name+".cir");
        const auto run = kr::simulate_spice(deck, settings);
        REQUIRE(run.passed);
        CHECK(run.json == kr::simulate_spice(deck, settings).json);
        kr::detail::JsonValue data;
        std::string error;
        REQUIRE(kr::detail::StrictJsonParser(run.json).parse(data, error));
        const auto& report = data.obj_val;
        CHECK(report.at("engine").str_val == "xyce");
        CHECK(report.at("version").str_val.starts_with("Xyce"));
        CHECK(report.at("netlist_sha256").str_val.size() == 64);
        CHECK(report.at("input_sha256").obj_val.at("deck").str_val.size() == 64);
        CHECK(report.at("command").arr_val.at(3).str_val == "deck.cir");
        const auto& convergence = report.at("convergence").obj_val;
        if (!live) CHECK(convergence.at("rejected_steps").num_val == 2);
        const auto& comparisons = report.at("comparisons").obj_val;
        for (const auto* engine : {"native", "ngspice"}) {
            const auto& result = comparisons.at(engine).obj_val;
            const auto verdict = result.at("verdict").str_val;
            if (std::string_view(engine) == "ngspice" && !with_ngspice) {
                if (!live) CHECK(verdict == "unavailable");
                if (verdict == "unavailable") continue;
            }
            REQUIRE(verdict == (name == "pair" ? "pass" : "compared"));
            const auto& errors = result.at("probes").arr_val;
            REQUIRE(errors.size() == run.probes.size());
            for (const auto& probe : errors)
                CHECK(probe.obj_val.at("peak_v").num_val < (name == "pair" ? 5e-4 : 1e-10));
        }
        const auto& first = run.probes.at(0);
        if (name == "amp") CHECK(first.samples.at(0).real() == Approx(-1).epsilon(.001));
        if (name == "pdn") {
            CHECK(run.axis == std::vector<double>{2, 1, 0});
            CHECK(first.samples.at(0).real() == Approx(.9));
        }
        if (name == "rc") {
            CHECK(first.samples.at(300).imag() < 0);
            CHECK(first.metrics.at("bandwidth") == Approx(1/(2*std::numbers::pi*1e-4)).epsilon(.005));
        }
        if (name == "pair") {
            CHECK(report.at("input_sha256").obj_val.contains("pex"));
            CHECK(run.axis.size() <= 50);
            CHECK(run.probes.at(1).metrics.at("crosstalk_peak") == Approx(.00143).margin(.00005));
            const auto full = kr::simulate_transient_record(deck, settings);
            CHECK(full.engine == "xyce");
            CHECK(full.time_s.size() == convergence.at("accepted_points").num_val);
            CHECK(full.time_s.size() > run.axis.size());
        }
    }
}

TEST_CASE("External SPICE imports four analyses without installed solvers", "[spice_sim][item637]") {
    TemporaryRoot root;
    Environment temp("TMPDIR", root.path.string()), tmp("TMP", root.path.string());
    Environment path("PATH", KR_MOCK_XYCE_DIR);
    round_trip(false, false);
    if (!variable("KR_TEST_NGSPICE").empty()) {
#ifdef _WIN32
        path.set(KR_MOCK_XYCE_DIR ";" + path.original);
#else
        path.set(KR_MOCK_XYCE_DIR ":" + path.original);
#endif
        round_trip(false, true);
    }
    CHECK(fs::is_empty(root.path));
}

TEST_CASE("External SPICE rejects failed jobs and malformed tables and removes all files", "[spice_sim][item637]") {
    TemporaryRoot root;
    Environment temp("TMPDIR", root.path.string()), tmp("TMP", root.path.string());
    Environment path("PATH", root.path.string());
    auto settings = xyce();
    const auto amp = fixture("amp.cir");
    CHECK_THROWS_WITH(kr::simulate_spice(amp, settings), ContainsSubstring("Cannot start Xyce"));
    CHECK(fs::is_empty(root.path));
    path.set(KR_MOCK_XYCE_DIR);
    for (const auto* fault : {"exit", "warning", "extra", "truncated", "nan", "wrong_probe", "missing",
                              "bad_log", "empty_field", "wrong_axis"}) {
        CAPTURE(fault);
        const auto directory = root.path/fault;
        REQUIRE(fs::create_directory(directory));
        temp.set(directory.string());
        tmp.set(directory.string());
        const bool dc = std::string_view(fault) == "empty_field" || std::string_view(fault) == "wrong_axis";
        CHECK_THROWS_AS(kr::simulate_spice(dc ? fixture("pdn.cir") : amp, settings), std::runtime_error);
        CHECK(fs::is_empty(directory));
    }
}

TEST_CASE("External SPICE refuses unsupported syntax before launch", "[spice_sim][item637]") {
    Environment path("PATH", "");
    auto settings = xyce();
    const std::string source = "V1 x 0 ac 1\nR1 x 0 1k\n";
    for (const auto* card : {".control", ".include other", ".options temp=30", ".print dc v(x)",
                             ".tran 1 4 uic", ".model d1 d(is=1p n=1)", ".op\n.end ignored", ".op()", ".op)", ".op,", ".op\nV2 y 0 pulse(0,,1 1 1 1 1 4)",
                             ".op\nV2 y 0 pulse(0 1 1 1 1 1 4",
                             ".op\n.end\n.dc V1 1 2 1", ".op\n.op", ".op\nV2 y 0 1 white 1n"}) {
        CAPTURE(card);
        CHECK_THROWS_WITH(kr::simulate_spice(source + ".probe x\n" + card, settings),
                          !ContainsSubstring("Cannot start Xyce"));
    }
    CHECK_THROWS_WITH(kr::simulate_spice(source + ".noise v(x) V1 lin 2 1 2", settings),
                      ContainsSubstring("Unsupported Xyce analysis"));
    settings.tune = "r1,E24,100,1k,dc_voltage,x,1";
    CHECK_THROWS_WITH(kr::simulate_spice(fixture("amp.cir"), settings), ContainsSubstring("tuning"));
}

TEST_CASE("External SPICE checks the installed serial solver when enabled", "[spice_sim][item637]") {
    if (!variable("KR_TEST_XYCE").empty()) round_trip(true, !variable("KR_TEST_NGSPICE").empty());
}

TEST_CASE("Both SPICE adapters check every model before simulator lookup", "[spice-sandbox][item906]") {
    // An empty search path prevents a process launch even if a check fails.
    Environment path("PATH", "");
    TemporaryRoot root;
    const auto project = fs::canonical(root.path)/"project";
    REQUIRE(fs::create_directory(project));
    const auto save = [&](const fs::path& file, const std::string& text) {
        std::ofstream out(file, std::ios::binary);
        out << text;
        out.close();
        REQUIRE(out.good());
    };
    kr::detail::ExternalSpiceDeck xy;
    xy.mode = "op";
    xy.roots = {project};
    kr::SpiceResult result;
    const std::string elements = "V1 in 0 1\nR1 in 0 1k\n";
    const std::string end = ".op\n.end\n";
    auto reject = [&](const std::string& card) {
        xy.elements = elements + card + "\n";
        save(project/"deck", xy.elements + end);
        CHECK_THROWS_WITH(kr::detail::run_isolated_ngspice(project), !ContainsSubstring("Cannot start"));
        CHECK_THROWS_WITH(kr::detail::run_xyce(xy, result), !ContainsSubstring("Cannot start"));
    };
    save(project/"vendor", ".LIB 'parts' tt\n");
    for (const auto* card : {".cOnTrOl\n+ ShElL", ".control\nsystem", ".control\nwrdata out v(in)",
                             ".control\nwrite log", ".control\nsource x", ".control\necho x > out",
                             ".control\nset x", ".control\ncd x", ".control\nsave all", ".cs x",
                             ".func x()", ".osdi x", "R2 in 0 `value`", "V2 b 0 1 | cmd",
                             ".print dc file=out v(in)", "+ .control", ".con\n+ trol", "cd folder"}) {
        CAPTURE(card);
        reject(card);
        save(project/"parts", ".lib TT\nR3 in 0 1k\n" + std::string(card) + "\n.endl\n");
        reject(".include vendor");
    }
    save(root.path/"outside", ".model private d\n");
    save(project/".secret", ".model private d\n");
    fs::create_hard_link(root.path/"outside", project/"hard");
    fs::create_symlink(root.path/"outside", project/"link");
    fs::create_directory_symlink(root.path, project/"alias");
    for (const std::string file : {"/etc/passwd", "../outside", ".secret", "link", "hard",
                                   "alias/outside", "./.secret", "models/./part"}) {
        CAPTURE(file);
        for (const auto& card : {".include " + file, ".lib " + file + " tt",
                                 ".model m FiLeSoUrCe (file=\"" + file + "\")"}) {
            save(project/"parts", ".lib tt\n" + card + "\n.endl tt\n");
            reject(".include vendor");
        }
    }
    save(project/"vendor", ".model good d\n");
    xy.elements = ".include ./vendor\n" + elements;
    save(project/"deck", xy.elements + end);
    CHECK_THROWS_WITH(kr::detail::run_isolated_ngspice(project), ContainsSubstring("Cannot start ngspice"));
    CHECK_THROWS_WITH(kr::detail::run_xyce(xy, result), ContainsSubstring("Cannot start Xyce"));
    xy.mode = "dc";
    xy.source = "v1\n.control";
    CHECK_THROWS_WITH(kr::detail::run_xyce(xy, result), ContainsSubstring("Invalid Xyce source"));
    xy.mode = "ac";
    xy.sweep = "lin\n.control";
    CHECK_THROWS_WITH(kr::detail::run_xyce(xy, result), ContainsSubstring("Invalid Xyce sweep"));
    fs::create_hard_link(project/"deck", project/"second");
    CHECK_THROWS_WITH(kr::detail::run_isolated_ngspice(project), ContainsSubstring("model file"));
}

TEST_CASE("ngspice runs a local vendor divider in a private directory", "[spice-sandbox][item906]") {
    if (variable("KR_TEST_NGSPICE").empty()) return;
    TemporaryRoot root;
    const auto project = fs::canonical(root.path);
    std::ofstream(project/"deck") << "* test\n.include vendor\nV1 in 0 2\nX1 in out divider\n.op\n.end\n";
    std::ofstream(project/"vendor") << ".lib parts tt\n";
    std::ofstream(project/"parts") << ".lib TT\n.subckt divider a b\nR1 a b 1k\nR2 b 0\n"
                                      "+ 1k ; equal values\n.ends divider\n.endl TT\n";
    REQUIRE(kr::detail::run_isolated_ngspice(project));
    CHECK(fs::file_size(project/"raw") > 0);
    CHECK(fs::file_size(project/"log") > 0);
    CHECK_FALSE(fs::exists(project/"scratch"));
}
}  // namespace
