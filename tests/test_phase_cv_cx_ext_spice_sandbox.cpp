// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <string>
#include <thread>

#ifdef KR_SPICE_LIMIT_PROBE
// Compile this translation unit separately without sanitizers for the live
// child. A distinct exit status proves that the child actually ran.
int main() {
#ifdef _WIN32
    char value[16]{};
    std::size_t size{};
    if (getenv_s(&size, value, sizeof(value), "NGSPICE_NO_INIT") || std::string(value) != "1") return 12;
    if (getenv_s(&size, nullptr, 0, "http_proxy") || size) return 13;
#else
    const auto* init = std::getenv("NGSPICE_NO_INIT");
    if (!init || std::string(init) != "1" || std::getenv("http_proxy")) return 12;
#endif
    std::ifstream deck("deck");
    std::string line;
    std::getline(deck, line);
    std::getline(deck, line);
    if (line == ".title wait") {
        std::this_thread::sleep_for(std::chrono::seconds(10));
        return 10;
    }
    if (line != ".title allocate") return 11;
    constexpr std::size_t bytes = 128U << 20;
    auto* data = static_cast<volatile unsigned char*>(std::malloc(bytes));
    if (!data) return 42;
    for (std::size_t i = 0; i < bytes; i += 4096)
        data[i] = 1;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::free(const_cast<unsigned char*>(data));
    return 0;
}
#else
#include "kr/cad_extension_platform.hpp"
#include "kr/spice_execution_sandbox.hpp"
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <cmath>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr::cad;
using enum Capability;
namespace sandbox = kr::spice_sandbox;
namespace fs = std::filesystem;
const Capabilities all{
    ReadBoard,           WriteBoardTransactional, ReadSchematic,      WriteSchematicTransactional,
    RegisterDrcProvider, RegisterUiWizard,        RecordReplayScripts};

Platform host() {
    Platform p({}, [](const Design& design) { return !design.board.nets.contains("blocked"); });
    p.install({"editor", all}, all);
    return p;
}

void populate(Transaction& tx) {
    auto& b = tx.board();
    b.nets["n"] = {"RF signal"};
    b.rules["floor"] = {"width", 120000};
    b.footprints["fp"] = {{100, -20}, "J1"};
    b.pads["1"] = {{100, -20}, 500000, 600000, "fp", "n"};
    b.tracks["t"] = {{1, -3}, {4, 5}, 150000, "n", "top"};
    b.arcs["a"] = {{0, 0}, {2, 1}, {3, 3}, 120000, "n", "bottom"};
    b.vias["v"] = {{-20, 700}, 500000, 200000, "n"};
    b.zones["z"] = {{{0, 0}, {0, 1}, {1, 1}}, "n", "top"};
    auto& s = tx.schematic();
    s.symbols["r"] = {{1, 2}, "R1", "1 k\"\\ohm"};
    s.nets["n"] = {"RF signal"};
    s.rules["r"] = {"gap", 20};
}

TEST_CASE("DOM capabilities and atomic rollback include recorder history", "[cad]") {
    auto p = host();
    CHECK_THROWS(p.install({"editor", all}, all));
    CHECK_THROWS(p.install({"denied", all}, {ReadBoard}));
    const Capabilities unknown{static_cast<Capability>(100)};
    CHECK_THROWS(p.install({"unknown", unknown}, unknown));
    p.install({"read", {ReadBoard}}, all);
    CHECK_THROWS(p.schematic("read"));
    CHECK_THROWS(p.board("absent"));
    CHECK_THROWS(p.recording("read"));
    CHECK_THROWS(p.edit("read", [](Transaction& tx) { tx.board(); }));
    CHECK_THROWS(p.edit("read", [](Transaction& tx) { tx.schematic(); }));
    CHECK_THROWS(p.undo());
    CHECK_THROWS(p.edit("editor", [](Transaction& tx) {
        populate(tx);
        tx.abort();
    }));
    CHECK_THROWS(p.edit("editor", [](Transaction& tx) {
        populate(tx);
        throw std::runtime_error("stop");
    }));
    CHECK_THROWS(p.edit("editor", [](Transaction& tx) {
        populate(tx);
        tx.board().nets["blocked"] = {"x"};
    }));
    CHECK_THROWS(p.edit("editor", [](Transaction& tx) {
        populate(tx);
        tx.board().vias.at("v").drill = 0;
    }));
    CHECK_THROWS(p.edit("editor", [&](Transaction&) { p.edit("editor", populate); }));
    CHECK(p.board("read").nets.empty());
    CHECK(p.schematic("editor").symbols.empty());
    CHECK(p.recording("editor") == "hrscr\n");
    p.edit("editor", populate);
    const auto original = p.recording("editor");
    p.edit("editor", [](Transaction& tx) {
        tx.board().zones.clear();
        tx.schematic().symbols.clear();
    });
    CHECK(p.board("read").zones.empty());
    p.undo();
    CHECK(p.recording("editor") == original);
    CHECK(p.board("read").zones.at("z").outline.size() == 3);
    CHECK(p.schematic("editor").symbols.at("r").value == "1 k\"\\ohm");
}

TEST_CASE("Canonical hrscr replays complete batches or nothing", "[cad]") {
    auto p = host();
    p.edit("editor", populate);
    p.edit("editor", [](Transaction& tx) {
        tx.board().tracks.erase("t");
        tx.board().vias.at("v").at.x = -9876543210LL;
        tx.schematic().nets.at("n").name = "sense";
    });
    const auto text = p.recording("editor");
    auto q = host();
    q.install({"limited", {ReadBoard, WriteBoardTransactional, RecordReplayScripts}}, all);
    q.replay("editor", q.recording("editor"));
    CHECK_THROWS(q.undo());
    CHECK_THROWS(q.replay("limited", text));
    for (auto tail : {"begin\nput via \"v\" 1\nend\n", "begin\nerase net \"missing\"\nend\n",
                      "begin\nput bogus \"x\"\nend\n", "begin\nexec \"x\"\nend\n",
                      "begin\nput zone \"z\" -1\nend\n", "begin\nput net \"blocked\" \"n\"\nend\n",
                      "begin\nput net \"x\"  \"noncanonical\"\nend\n", "begin\n", "end\n"}) {
        CHECK_THROWS(q.replay("editor", text + tail));
        CHECK(q.board("editor").nets.empty());
    }
    q.replay("editor", text);
    CHECK(q.recording("editor") == text);
    CHECK(q.schematic("editor").nets.at("n").name == "sense");
    CHECK(q.board("editor").tracks.empty());
    CHECK(q.board("editor").vias.at("v").at.x == -9876543210LL);
    const auto hash = board_sha256(q.board("editor"));
    CHECK(hash == board_sha256(p.board("editor")));
    CHECK(hash == "e5f0929593d904e02857e65aba24033f8c0d58b2bd3b8e7968e45f74079fc2f1");
    q.undo();
    CHECK(q.board("editor").nets.empty());
}

TEST_CASE("Live DRC findings have stable exact witnesses", "[cad]") {
    auto p = host();
    p.edit("editor", populate);
    for (int i : {4, 3, 2, 1}) {
        p.register_drc("editor", std::to_string(i), [i](const Board& board) {
            auto point = board.vias.at("v").at;
            return std::vector<Finding>{{"clearance", Severity::Error, "Too close", {point.x - i, point.y}}};
        });
    }
    const auto serial = p.check();
    const auto parallel = p.check(4);
    REQUIRE(serial.size() == 4);
    REQUIRE(parallel.size() == serial.size());
    for (std::size_t i = 0; i < serial.size(); ++i) {
        CHECK(serial[i].witness.x == -24 + static_cast<Nm>(i));
        CHECK(parallel[i].witness == serial[i].witness);
        CHECK(parallel[i].witness.y == 700);
        CHECK(parallel[i].message == serial[i].message);
        CHECK(parallel[i].severity == serial[i].severity);
        CHECK(parallel[i].code == serial[i].code);
    }
    p.register_minimum("editor", "trace",
                       {Measure::TrackWidth, 150001, "width", Severity::Error, "Too narrow"});
    p.register_minimum("editor", "via", {Measure::ViaDrill, 200000, "drill", Severity::Warning, "Small drill"});
    p.register_minimum("editor", "pad", {Measure::PadWidth, 500001, "pad", Severity::Info, "Small pad"});
    const auto findings = p.check(4);
    REQUIRE(findings.size() == 6);
    CHECK(findings[4].witness == (Point{100, -20}));
    CHECK(findings[5].witness == (Point{1, -3}));
    CHECK_THROWS(p.check(0));
    CHECK_THROWS(p.register_drc("editor", "1", {}));
}

TEST_CASE("Parametric footprint, waveguide and fence share preview and apply", "[cad]") {
    auto p = host();
    p.edit("editor", [](Transaction& tx) {
        tx.board().nets["rf"] = {"RF"};
        tx.board().nets["g"] = {"GND"};
    });
    p.register_waveguide("editor", "RF", "rf", "g");
    auto schema = p.form("editor", "RF");
    CHECK(schema.size() == 6);
    Inputs input{{"width", "0.250001mm"}, {"layer", "top"},  {"launch", "true"},
                 {"fence", "true"},       {"length", "4mm"}, {"pitch", "1mm"}};
    auto preview = p.preview("editor", "RF", input);
    CHECK(preview.vias.size() == 10);
    CHECK(preview.pads.at("RF").width == 250001);
    CHECK(p.board("editor").tracks.empty());
    for (auto value : {"1", "10um", "nanmm", "0.0000001mm", "12mm", "-1mm", "0mm"}) {
        auto invalid = input;
        invalid["width"] = value;
        CHECK_THROWS(p.apply("editor", "RF", invalid));
    }
    for (auto key : {"layer", "launch", "fence"}) {
        auto invalid = input;
        invalid[key] = "bad";
        CHECK_THROWS(p.preview("editor", "RF", invalid));
    }
    CHECK_THROWS(p.apply("editor", "RF", {}));
    schema.front().unit = "m";
    CHECK_THROWS(p.register_wizard("editor", "bad", schema, [](Board&, const Values&) {}));
    p.apply("editor", "RF", input);
    CHECK(board_sha256(p.board("editor")) == board_sha256(preview));
    CHECK_THROWS(p.apply("editor", "RF", input));
    CHECK(p.board("editor").vias.size() == 10);
    p.undo();
    CHECK(p.board("editor").vias.empty());
}

struct Scratch {
    fs::path path = fs::canonical(fs::temp_directory_path()) /
                    ("kr-spice-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch() { REQUIRE(fs::create_directory(path)); }
    ~Scratch() {
        std::error_code error;
        fs::remove_all(path, error);
    }
    void save(const fs::path& name, const std::string& text) const {
        std::ofstream out(path / name, std::ios::binary);
        out << text;
        out.close();
        REQUIRE(out.good());
    }
};

const std::string circuit = "* buffered RC\nV1 in 0 DC 1\nR1 in mid 1k\nC1 mid 0 1u\n"
                            "E1 out 0 mid out 1e5\nR2 out 0 10k\n.op\n.end\n";

TEST_CASE("Only safe SPICE cards reach the child", "[spice-sandbox]") {
    const std::string prefix = "V1 a 0 1\n";
    const auto good = sandbox::sanitize(prefix + "* note\r\nR1 a 0 ; comment\n+ 1k $ resistor\n"
                                                 ".op\n.end\n",
                                        {});
    CHECK(good.find("R1 a 0 1k\n") != good.npos);
    for (auto op : {"run", "shell", "SYSTEM", "cd", "wrdata", "write", "save", "source", "let x = 1",
                    "let x = "
                    "\x60"
                    "cmd"
                    "\x60",
                    "echo > log", "osdi module", "unknown", "run now", "run; shell", "run\n+ shell", ".control",
                    "print a > log", ".include model", "print $&x"}) {
        CAPTURE(op);
        CHECK_THROWS(sandbox::sanitize(prefix + ".CoNtRoL\n" + op + "\n.endc\n.end\n", {}));
    }
    for (auto card : {".control", ".osdi bad", ".load bad", ".unknown", ".save all", ".lib", ".include \"bad",
                      ".include missing", ".include foo bar", ".shell", ".endc",
                      ".model x FiLeSoUrCe(file=bad)", ".model x\n+ filesource (foo)", "A1 a b filesource",
                      "R1 a b 1 > out", "V2 a 0 1\r.control", ".end\nR2 a b 1"}) {
        CAPTURE(card);
        CHECK_THROWS(sandbox::sanitize(prefix + card + "\n.end\n", {}));
    }
    CHECK_THROWS(sandbox::sanitize("+ run\n.end\n", {}));
    CHECK_THROWS(sandbox::sanitize(".end\n", {}));
    CHECK_THROWS(sandbox::sanitize(std::string(65537, '*') + "\n" + circuit, {}));
}

TEST_CASE("Model paths are resolved inside roots and never reopened by the simulator", "[spice-sandbox]") {
    Scratch dir;
    sandbox::Options options{{dir.path}};
    REQUIRE(fs::create_directory(dir.path / "models"));
    dir.save("models/part", ".lib 'parts.lib' tt\n");
    dir.save("models/parts.lib", ".lib ss\n.model slow d\n.endl ss\n.lib TT\n.model fast d\n.endl TT\n");
    auto clean = sandbox::sanitize(".include \"./models/part\"\n" + circuit, options);
    CHECK(clean.find(".model fast d") != clean.npos);
    CHECK(clean.find("slow") == clean.npos);
    CHECK(clean.find(".include") == clean.npos);
    dir.save("models/part", ".include external\n");
    dir.save("external", ".model x d\n");
    CHECK(sandbox::sanitize(".include models/part\n" + circuit, options).find(".model x d") != clean.npos);
    dir.save("external", ".include external\n");
    CHECK_THROWS(sandbox::sanitize(".include external\n" + circuit, options));
    dir.save("external", ".control\nshell\n.endc\n");
    CHECK_THROWS(sandbox::sanitize(".include models/part\n" + circuit, options));
    dir.save(".env", ".model private d\n");
    dir.save("valid", ".model valid d\n");
    fs::create_hard_link(dir.path / "valid", dir.path / "hard");
    for (auto path : {".env", ".ssh/config", ".bashrc", "../outside", "models/../part", "models/.hidden/file",
                      "hard", "valid", "missing", "models", "/outside", "drive:stream", "..\\outside"}) {
        CAPTURE(path);
        CHECK_THROWS(sandbox::sanitize(std::string(".include ") + path + "\n" + circuit, options));
        CHECK_THROWS(sandbox::sanitize(std::string(".lib ") + path + " tt\n" + circuit, options));
    }
    dir.save("plain", ".model safe d\n");
    fs::create_symlink(dir.path / "plain", dir.path / "link");
    dir.save("models/part", ".model safe d\n");
    fs::create_directory_symlink(dir.path / "models", dir.path / "alias");
    CHECK(sandbox::sanitize(".include models/part\n" + circuit, options).find("safe") != std::string::npos);
    CHECK_THROWS(sandbox::sanitize(".include link\n" + circuit, options));
    CHECK_THROWS(sandbox::sanitize(".include alias/part\n" + circuit, options));
}

TEST_CASE("Model size and cumulative limits include repeated references and source bytes", "[spice-sandbox]") {
    Scratch dir;
    sandbox::Options options{{dir.path}};
    std::string block(65535, ' ');
    block.front() = '*';
    block += '\n';
    {
        std::ofstream large(dir.path / "large", std::ios::binary);
        for (int i = 0; i < 256; ++i)
            large << block;
    }
    REQUIRE(fs::file_size(dir.path / "large") == sandbox::model_limit);
    std::string input = ".include large\n";
    CHECK(sandbox::sanitize(input + circuit, options).find("V1 in") != std::string::npos);
    const auto workspace = dir.path / "refused";
    const auto repeated = input + input + input + input + circuit;
    CHECK_THROWS(sandbox::sanitize(repeated, options));
    CHECK_THROWS(sandbox::run(KR_SPICE_PROBE_PATH, workspace, repeated, options));
    CHECK_FALSE(fs::exists(workspace));
    fs::resize_file(dir.path / "large", sandbox::model_limit + 1);
    CHECK_THROWS(sandbox::sanitize(input + circuit, options));
    CHECK_THROWS(sandbox::run(KR_SPICE_PROBE_PATH, workspace, input + circuit, options));
    CHECK_FALSE(fs::exists(workspace));
    CHECK_THROWS(sandbox::sanitize(std::string(sandbox::input_limit + 1, ' '), options));
}

fs::path setting(const char* key) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t size{};
    REQUIRE(_dupenv_s(&value, &size, key) == 0);
    fs::path path(value ? value : "");
    std::free(value);
    return path;
#else
    auto* value = std::getenv(key);
    return value ? value : "";
#endif
}

TEST_CASE("Live allocation denial and timeout are distinct from startup failure", "[spice-sandbox]") {
    const fs::path probe(KR_SPICE_PROBE_PATH);
    Scratch dir;
    sandbox::Options options;
    CHECK_THROWS(sandbox::run(probe, dir.path / "unsafe", ".control\nshell\n.endc\n" + circuit, options));
    CHECK_FALSE(fs::exists(dir.path / "unsafe"));
    const auto allocate = ".title allocate\n" + circuit;
    REQUIRE(sandbox::run(probe, dir.path / "baseline", allocate, options).success());
    options.memory_bytes = 64ULL << 20;
    auto capped = sandbox::run(probe, dir.path / "limited", allocate, options);
    CHECK_FALSE(capped.timed_out);
#ifdef __APPLE__
    CHECK(capped.rss_exceeded);
#else
    CHECK(capped.exit_code == 42);
#endif
    options.timeout = std::chrono::milliseconds(100);
    auto timeout = sandbox::run(probe, dir.path / "timeout", ".title wait\n" + circuit, options);
    CHECK(timeout.timed_out);
    CHECK_FALSE(timeout.success());
    options.memory_bytes = sandbox::memory_limit + 1;
    CHECK_THROWS(sandbox::run(probe, dir.path / "excess", circuit, options));
    options.memory_bytes = 0;
    CHECK_THROWS(sandbox::run(probe, dir.path / "none", circuit, options));
}

TEST_CASE("Live batch simulation of a buffered RC circuit", "[spice-sandbox]") {
    const auto exe = setting("KR_SPICE_BATCH_EXE");
    if (exe.empty()) SKIP("Set KR_SPICE_BATCH_EXE to the installed batch simulator");
    Scratch dir;
    const auto output = dir.path / "simulation";
    auto result = sandbox::run(exe, output, circuit, {});
    std::ifstream log(output / "log");
    std::string report((std::istreambuf_iterator<char>(log)), {});
    INFO(report);
    REQUIRE(result.success());
    REQUIRE(fs::file_size(output / "raw") > 0);
    std::ifstream raw(output / "raw", std::ios::binary);
    std::string header, line;
    int index = -1;
    while (std::getline(raw, line) && !line.starts_with("Binary:") && !line.starts_with("Values:")) {
        header += line;
        if (line.find("v(out)") != line.npos) {
            std::istringstream variable(line);
            REQUIRE(bool(variable >> index));
        }
    }
    REQUIRE(index >= 0);
    REQUIRE(header.find("No. Points: 1") != std::string::npos);
    double voltage{};
    if (line.starts_with("Values:")) {
        int sample = -1;
        REQUIRE(bool(raw >> sample));
        REQUIRE(sample == 0);
        for (int i = 0; i <= index; ++i)
            REQUIRE(bool(raw >> voltage));
    } else {
        REQUIRE(line.starts_with("Binary:"));
        raw.seekg(static_cast<std::streamoff>(index) * sizeof(double), std::ios::cur);
        REQUIRE(bool(raw.read(reinterpret_cast<char*>(&voltage), sizeof(voltage))));
    }
    CHECK(std::abs(voltage - 100000.0 / 100001.0) < 1e-8);
}
} // namespace
#endif
