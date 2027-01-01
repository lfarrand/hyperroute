// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/thermal_bci_rom_fmu_idf.hpp"
#include "kr/supply_chain_risk_msri.hpp"
#include "kr/mbe_reqif_library_gov.hpp"
#include "kr/input_sha256.hpp"
#include "../src/gerber_zip.hpp"
#include "../src/strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <sstream>

namespace {
using namespace kr::thermal_exchange;
namespace fs = std::filesystem;
using kr::input_sha256;

Network board_network() {
    Network net;
    for (size_t i = 0; i < 4; ++i) {
        double power = 1. + i;
        net.nodes.push_back({2., .005, power});
        net.nodes.push_back({2.05, .0052, power * 1.04});
        net.links.push_back({2 * i, 2 * i + 1, 40});
        if (i) {
            net.links.push_back({2 * i - 2, 2 * i, .45});
            net.links.push_back({2 * i - 1, 2 * i + 1, .47});
        }
    }
    return net;
}
TEST_CASE("901 projection retains boundary ports across convection and load changes", "[cw][rom]") {
    const auto net = board_network();
    const Rom full(net), rom(net, {0, 0, 1, 1, 2, 2, 3, 3});
    CHECK(rom.capacity().size() == 4);
    CHECK(rom.conductance().size() == 16);
    CHECK(std::abs(rom.conductance()[1] + .92) < 1e-14);
    CHECK(std::abs(rom.area()[0] - .0102) < 1e-14);
    CHECK(std::abs(rom.power()[1] - 4.08) < 1e-14);
    for (double h : {5., 25., 100.}) {
        auto error = [&](const Vector &reference, const Vector &reduced) {
            auto lifted = rom.expand(reduced);
            double worst = 0;
            for (size_t i = 0; i < reference.size(); ++i)
                worst = std::max(worst, std::abs(lifted[i] - reference[i]) / (reference[i] - 23));
            return 100 * worst;
        };
        auto steady = full.steady(h, 23);
        double balance = 0;
        for (size_t i = 0; i < steady.size(); ++i)
            balance += h * full.area()[i] * (steady[i] - 23) - full.power()[i];
        CHECK(std::abs(balance) < 1e-10);
        double steady_error = error(steady, rom.steady(h, 23)), peak = 0;
        Vector x(8, 23), y(4, 23);
        for (int i = 0; i < 500; ++i) {
            double load = i < 200 ? 1 : .3;
            x = full.step(x, .125, h, 23, load);
            y = rom.step(y, .125, h, 23, load);
            peak = std::max(peak, error(x, y));
        }
        CAPTURE(h, steady_error, peak);
        CHECK(steady_error < 1.5);
        CHECK(peak < 1.5);
    }
    CHECK_THROWS(rom.expand({}));
    CHECK_THROWS(rom.step({0}, 0, 1, 1));
    CHECK_THROWS(rom.steady(0, 25));
    CHECK_THROWS(Rom(net, {0, 1}));
    CHECK_THROWS(Rom(net, {0, 0, 2, 2, 2, 2, 2, 2}));
    CHECK_THROWS(Rom(Network{{{1, 0, 1}}, {}}).steady(1, 25));
    CHECK_THROWS(Rom(Network{{{1, 1, 1}}, {{0, 1, 1}}}));
}

TEST_CASE("901 copper unions, material mixtures and two independent conserved heat fields", "[cw][spatial]") {
    Grid g{3,
           2,
           .01,
           .02,
           {{.0001,
             {{0, 0, .012, .04}, {.007, 0, .015, .04}},
             {{{.003, .004, .021, .038}, 1.7, 0}, {{0, 0, .01, .02}, 0, 2.5}}},
            {.0002, {}, {{{0, 0, .03, .04}, .6, .75}}}}};
    auto out = rasterize(g);
    REQUIRE(out.cells.size() == 12);
    CHECK(out.cells[0].fraction == 1);
    auto middle = out.cells[1];
    CHECK(std::abs(middle.fraction - .5) < 1e-12);
    CHECK(std::abs(middle.k_xy - 200.15) < 1e-10);
    CHECK(std::abs(middle.k_z - 1 / (.5 / 400 + .5 / .3)) < 1e-10);
    CHECK(std::abs(middle.modulus_gpa - 65) < 1e-10);
    CHECK(middle.cte_ppm_k > 14);
    CHECK(middle.cte_ppm_k < 17);
    CHECK(out.cells[2].fraction == 0);
    CHECK(out.cells[0].component_w == 2.5);
    double joule = 0, parts = 0, total = 0;
    for (size_t i = 0; i < out.cells.size(); ++i) {
        auto c = out.cells[i];
        joule += c.joule_w;
        parts += c.component_w;
        total += c.density_w_m3 * g.dx_m * g.dy_m * g.layers[i / 6].thickness_m;
    }
    CHECK(std::abs(joule - 2.3) < 1e-9);
    CHECK(std::abs(parts - 3.25) < 1e-9);
    CHECK(std::abs(total - 5.55) < 1e-9);
    auto again = rasterize(g);
    CHECK(again.json == out.json);
    CHECK(again.vtk == out.vtk);
    CHECK(again.ecxml == out.ecxml);
    kr::detail::JsonValue parsed;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(out.json).parse(parsed, error));
    CHECK(parsed.obj_val.at("layers").arr_val.size() == 2);
    CHECK(out.vtk.find("CELL_DATA 12") != std::string::npos);
    CHECK(out.ecxml.find("<orthotropic>") != std::string::npos);
    CHECK(out.ecxml.find("<solid3dBlock>") != std::string::npos);
    CHECK(out.ecxml.find("density_w_m3=") != std::string::npos);
    g.layers[0].losses[0].region.x0 = -1;
    CHECK_THROWS(rasterize(g));
    g.nx = 0;
    CHECK_THROWS(rasterize(g));
}

TEST_CASE("901 source FMU archives describe the actual implicit thermal step", "[cw][fmi]") {
    const Rom rom(board_network(), {0, 0, 1, 1, 2, 2, 3, 3});
    for (auto format : {Fmi::two, Fmi::three}) {
        auto fm = package(rom, format, .125, 25, 23);
        CHECK(fm.archive == package(rom, format, .125, 25, 23).archive);
        std::map<std::string, std::string> files;
        kr::gerber_zip::read(fm.archive, [&](auto name, auto bytes) { files.emplace(name, bytes); });
        CHECK(files.at("modelDescription.xml") == fm.model_description);
        CHECK(files.at("sources/thermal.c") == fm.source);
        CHECK(files.contains("sources/buildDescription.xml") == (format == Fmi::three));
        for (auto field : {"Boolean", "current_A", "channels", "temperature_C",
                           "canHandleVariableCommunicationStepSize=\"false\""})
            CHECK(fm.model_description.find(field) != std::string::npos);
        CHECK(fm.source.find(format == Fmi::three ? "fmi3DoStep" : "fmi2DoStep") != std::string::npos);
        // Read back the serialized column-major transition, then apply a current pulse.
        auto start = fm.source.find("drive[N]={");
        REQUIRE(start != std::string::npos);
        auto data = fm.source.substr(start + 10);
        data.replace(data.find("static const double transition[N][N]"), 36, " ");
        for (auto &c : data)
            if (std::string_view("{},;=").find(c) != std::string_view::npos)
                c = ' ';
        std::istringstream coefficients(data);
        Vector drive(4), matrix(16), rise(4), reference(4, 23);
        for (auto &x : drive)
            REQUIRE(bool(coefficients >> x));
        for (auto &x : matrix)
            REQUIRE(bool(coefficients >> x));
        double worst = 0;
        for (int k = 0; k < 120; ++k) {
            double load = k < 60 ? 2 * 1.5 * 1.5 : 0;
            Vector next(4);
            for (size_t i = 0; i < 4; ++i) {
                next[i] = drive[i] * load;
                for (size_t j = 0; j < 4; ++j)
                    next[i] += matrix[4 * j + i] * rise[j];
            }
            rise = next;
            reference = rom.step(reference, .125, 25, 23, load);
            worst = std::max(worst, std::abs(reference[0] - 23 - rise[0]));
        }
        CHECK(worst < 1e-10);
    }
    CHECK_THROWS(package(rom, Fmi::two, 1, 10, 25, 4));
}

TEST_CASE("901 metric IDF retains cutouts, placements and unsupported-section reports", "[cw][idf]") {
    Loop outer{{0, 0}, {40, 0}, {40, 20}, {0, 20}, {0, 0}};
    Loop slot{{4, 3}, {4, 6}, {8, 6, -180}, {8, 3}, {4, 3, -180}};
    Exchange exchange;
    auto &board = exchange.board;
    board.name = "Board A";
    board.thickness = 1.6;
    board.contours = {outer, slot, {{15, 2}, {15, 4}, {17, 4}, {15, 2}}, {{25, 10}, {26, 10, -360}}};
    board.holes.push_back({3, 8, 7});
    board.keepouts.push_back({"TOP", 2, outer});
    board.components.push_back({"Case A", "P", 4.75, outer});
    board.components.push_back({"Bracket", "P2", 3, outer, true});
    board.placements.push_back({"Case A", "P", "U1", 15, 12, 0, 90, "BOTTOM", "PLACED"});
    auto files = write_idf(exchange);
    auto back = read_idf(files.emn, files.emp);
    REQUIRE(back.losses.empty());
    REQUIRE(back.board.contours.size() == 4);
    CHECK(back.board.contours[1][2].angle == -180);
    CHECK(back.board.contours[3][1].angle == -360);
    CHECK(back.board.components.at(1).mechanical);
    CHECK(back.board.holes.at(0).diameter == 3);
    CHECK(back.board.keepouts.at(0).height == 2);
    CHECK(back.board.components.at(0).height == 4.75);
    CHECK(back.board.placements.at(0).rotation == 90);
    CHECK(write_idf(back).emn == files.emn);
    CHECK(write_idf(back).emp == files.emp);
    files.emn += "\n# metadata\n.NOTES\ntext\n.END_NOTES\n";
    files.emp.insert(files.emp.find(".END_ELECTRICAL"), "PROP key value\n");
    files.emn.replace(files.emn.find("ECAD"), 4, "MCAD");
    CHECK_THROWS(read_idf(files.emn + ".NOTES\n.BOARD_OUTLINE\n.END_NOTES\n", files.emp));
    auto partial = read_idf(files.emn, files.emp);
    REQUIRE(partial.losses.size() == 3);
    CHECK(partial.losses[1].find(".NOTES") != std::string::npos);
    CHECK(write_idf(partial).losses == partial.losses);
    CHECK_THROWS(read_idf(files.emn + ".EXTRA\n", files.emp));
    auto bad = files.emn;
    bad.replace(bad.find("1 4 3 0"), 1, "9");
    CHECK_THROWS(read_idf(bad, files.emp));
    board.contours[1].pop_back();
    CHECK_THROWS(write_idf(exchange));
}

const std::string csv_header =
    "date,part,pinout_sha256,supplier,fab,commodity,cost_micros,available,lead_days,nrnd,eol\n";
const auto pinout = input_sha256("1:power,2:signal");
const std::string first = "2026-01-01,A," + pinout + ",S,F,C,1000,50,10|20,2026-02-01,2026-07-01\n";
TEST_CASE("902 supply date, digest, history and schema are mandatory", "[cw][msri]") {
    using namespace kr::msri;
    auto run = [](const std::string &text, Format format = Format::csv) {
        return simulate(text, format, "2026-01-11", 10, 10, {{"A", 2}});
    };
    const std::string json =
        R"([{"date":"2026-01-01","part":"A","pinout_sha256":")" + pinout +
        R"(","supplier":"S","fab":"F","commodity":"C","cost_micros":1000,"available":50,"lead_days":"10|20","nrnd":"2026-02-01","eol":"2026-07-01"}])";
    const auto r = run(csv_header + first);
    CHECK(r.age_days == 10);
    CHECK(run(json, Format::json).bom.index == r.bom.index);
    CHECK(std::abs(r.bom.index - (50. + 20. / 3 + .4 * 20)) < 1e-12);
    CHECK(r.parts.at("A").lead_sigma_days == 5.);
    CHECK(r.bom.curve.at(0).nrnd_pct == 0.);
    CHECK(r.bom.curve.at(1).nrnd_pct == 100.);
    CHECK(r.bom.curve.at(2).eol_pct == 100.);
    CHECK(r.bom.curve.at(2).nrnd_pct == 0.);
    CHECK_THROWS(run(csv_header + first + first));
    CHECK_THROWS(run(csv_header + first.substr(0, 20)));
    CHECK_THROWS(run(first));
    CHECK_THROWS(run("[]", Format::json));
    CHECK_THROWS(run("[{}]", Format::json));
    CHECK_THROWS(run(json + "!", Format::json));
    for (const auto &date : {"2025-12-31", "2026-02-30", "2026-01-12", "bad-date"})
        CHECK_THROWS(run(csv_header + date + first.substr(10)));
    auto bad = first;
    bad[bad.find(pinout)] = 'z';
    CHECK_THROWS(run(csv_header + bad));
    CHECK_THROWS(run(csv_header + first + "2026-01-02,B" + first.substr(12)));
    CHECK_THROWS(simulate(json, Format::json, "2026-02-01", 10, 1, {{"A", 1}}));
    CHECK_THROWS(simulate(json, Format::json, "2026-01-11", 10, 0, {{"A", 1}}));
}

TEST_CASE("902 outage counts complete builds and second sourcing respects approved pinouts", "[cw][msri]") {
    using namespace kr::msri;
    auto row = [](std::string id, std::string data, const std::string &digest = pinout) {
        return "2026-01-01," + id + "," + digest + "," + data + "\n";
    };
    auto data = csv_header + first + row("B", "T,F,D,1200,9,10|10,,") + row("C", "U,G,D,1100,20,10|10,,") +
                row("D", "V,H,E,1300,50,10|10,,") + row("D2", "V,H,E,1300,50,10|10,,") +
                row("X", "V,H,E,800,50,10|10,,", input_sha256("swapped")) +
                row("Y", "Y,J,K,800,50,10|10,,2025-12-31") + row("Z", "S,F,C,1000,60,0|200,2025-01-01,");
    auto run = [&](std::vector<Line> lines) {
        for (auto &line : lines)
            line.verified_pinout_sha256 = pinout;
        return simulate(data, Format::csv, "2026-01-01", 0, 10, lines);
    };
    CHECK_THROWS(simulate(data, Format::csv, "2026-01-01", 0, 10, {{"A", 1, {}, {"C"}}}));
    const auto r = run({{"A", 2, {"B"}, {"D", "X", "Y", "missing", "C", "C"}}, {"Z", 1}});
    auto tied = run({{"A", 1, {}, {"D2", "D"}}});
    REQUIRE(tied.ranking.size() == 2);
    CHECK(tied.ranking.at(0).alternate == "D");
    CHECK(r.baseline.halted_boards == 0);
    CHECK(run({{"B", 2}}).baseline.halted_boards == 6);
    CHECK(r.refused.at({"A", "X"}) == "pinout mismatch");
    CHECK(r.refused.at({"A", "Y"}) == "unavailable");
    CHECK(r.refused.contains({"A", "missing"}));
    REQUIRE(r.ranking.size() == 2);
    CHECK(r.ranking[0].alternate == "C");
    CHECK(r.ranking[0].delta_micros == 100);
    CHECK(r.ranking[0].new_bom_index < r.bom.index);
    auto changed = run({{"A", 2, {"B", "C"}}, {"Z", 1}});
    CHECK(std::abs(changed.bom.index - r.ranking[0].new_bom_index) < 1e-12);
    CHECK(std::abs(r.bom.index - (2 * r.parts.at("A").index + r.parts.at("Z").index) / 3) < 1e-12);
    auto outage = [&](std::string kind, std::string name) {
        for (const auto &o : r.outages)
            if (o.kind == kind && o.name == name)
                return o;
        throw std::runtime_error("missing outage");
    };
    CHECK(outage("supplier", "S").build_pct == 100);
    CHECK(outage("fab", "F").lines_pct == 100);
    CHECK(outage("commodity", "D").build_pct == 0);
    auto isolated = run({{"A", 2, {"B"}}, {"C", 1}});
    auto s = std::find_if(isolated.outages.begin(), isolated.outages.end(),
                          [](const auto &o) { return o.name == "S"; });
    REQUIRE(s != isolated.outages.end());
    CHECK(s->build_pct == 60);
    CHECK(s->lines_pct == 50);
    CHECK(std::abs(s->exposed_placements_pct - 100. / 3) < 1e-12);
    CHECK(s->short_lines == std::vector<std::string>{"A"});
    CHECK_THROWS(run({{"A", 2, {"X"}}}));
    CHECK_THROWS(run({{"A", 2, {"B"}}, {"B", 1}}));
    CHECK(run({{"C", 1, {}, {"A"}}}).ranking.at(0).delta_micros == -100);
    CHECK(run({{"A", 1, {}, {"Z"}}}).refused.contains({"A", "Z"}));
}

TEST_CASE("903 regression suite replays every bound digest and rejects stale revisions", "[cw][mbe]") {
    using namespace kr::mbe;
    kr::ReqIfRequirement req;
    req.id = "R&<>\"1";
    req.sha256 = input_sha256("electrical requirement");
    req.checks = {"DRC", "DFM", "SI", "Thermal", "SPICE"};
    auto extra = req;
    extra.id = "R2";
    extra.checks = {"DFM"};
    extra.sha256 = input_sha256("DFM requirement");
    extra.variants = {"Pro"};
    Suite suite{{req, extra},
                {{"Base", {input_sha256("board"), input_sha256("base")}},
                 {"Pro", {input_sha256("board"), input_sha256("pro")}}},
                {}};
    std::vector<Evidence> reports;
    for (const auto &[v, rev] : suite.builds)
        for (const auto &check : req.checks)
            reports.push_back({req.id, req.sha256, v, check, rev, true, "report " + v + check});
    reports.push_back({"R2", extra.sha256, "Pro", "DFM", suite.builds.at("Pro"), true, "DFM evidence"});
    const auto records = populate(suite, reports);
    REQUIRE(records.passed);
    CHECK(records.xml.find("R&amp;&lt;&gt;&quot;1") != std::string::npos);
    CHECK(records.xml.find(records.head_sha256) != std::string::npos);
    CHECK(records.xml.find("1970-01-01T00:00:00Z") != std::string::npos);
    std::reverse(reports.begin(), reports.end());
    CHECK(verify(suite, reports, records, records.head_sha256));
    auto tampered = records;
    tampered.xml.replace(tampered.xml.find("pass"), 4, "fail");
    CHECK_FALSE(verify(suite, reports, tampered, records.head_sha256));
    reports.front().passed = false;
    auto failed = populate(suite, reports);
    CHECK_FALSE(failed.passed);
    CHECK_FALSE(verify(suite, reports, failed, records.head_sha256));
    reports.front().passed = true;
    reports.back().report_bytes += "!";
    CHECK_FALSE(verify(suite, reports, records, records.head_sha256));
    reports.back().report_bytes.pop_back();
    auto stale = reports;
    stale.front().revision.variant_sha256 = input_sha256("base");
    CHECK_FALSE(verify(suite, stale, records, records.head_sha256));
    stale = reports;
    stale[1].revision.board_sha256 = input_sha256("previous board");
    CHECK_THROWS(populate(suite, stale));
    stale = reports;
    stale.front().requirement_sha256 = req.sha256;
    CHECK_THROWS(populate(suite, stale));
    reports.push_back(reports.front());
    CHECK_THROWS(populate(suite, reports));
    reports.back().check = "unknown";
    CHECK_THROWS(populate(suite, reports));
    reports.resize(3);
    CHECK_THROWS(populate(suite, reports));
}

TEST_CASE("903 functional units conserve pins and plated lands retain drill clearance", "[cw][mbe]") {
    using namespace kr::mbe;
    std::vector<Pin> pins;
    for (int i = 1; i <= 500; ++i)
        pins.push_back({std::to_string(i), "Signal", static_cast<Group>(i % 5),
                        i % 5 ? static_cast<Role>(i % 3) : Role::Supply, i % 5 != 0 && i % 3 == 0});
    for (auto standard : {Standard::IEEE315, Standard::IEC60617}) {
        auto units = synthesize(pins, standard, 32);
        REQUIRE(units.size() == 20);
        std::reverse(pins.begin(), pins.end());
        auto reversed = synthesize(pins, standard, 32);
        std::set<std::string> numbers;
        for (size_t i = 0; i < units.size(); ++i) {
            const auto &u = units[i];
            CHECK(u.contacts.size() <= 32);
            size_t j = 0;
            for (const auto &c : u.contacts) {
                CHECK(c.pin.group == u.group);
                CHECK(c.pin.number == reversed[i].contacts[j++].pin.number);
                CHECK(c.connection.y < u.body_size.y);
                if (c.pin.group == Group::Clock)
                    CHECK_FALSE(c.mark.empty());
                REQUIRE(numbers.insert(c.pin.number).second);
            }
        }
        CHECK(numbers.size() == pins.size());
    }
    pins.push_back(pins.front());
    CHECK_THROWS(synthesize(pins, Standard::IEEE315));
    auto pad = chamfered(1600, 1400, 200, 700, 25, 6);
    CHECK(pad.hole->finished == 650);
    REQUIRE(pad.lands.size() == 6);
    const auto &polygon = pad.lands.at(5).polygon;
    REQUIRE(polygon.size() == 8);
    double twice_area = 0;
    for (size_t i = 0; i < 8; ++i)
        twice_area += kr::cross(polygon[i], polygon[(i + 1) % 8]);
    CHECK(twice_area == 2 * (1600 * 1400 - 2 * 200 * 200));
    CHECK_THROWS(chamfered(1200, 1200, 590, 1000, 25, 2));
    CHECK_THROWS(chamfered(1200, 1200, 650, 500, 25, 2));
}

TEST_CASE("903 local library digests follow UUID moves and expose drift across projects", "[cw][mbe]") {
    using namespace kr::mbe;
    struct Sandbox {
        fs::path path;
        ~Sandbox() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    };
    auto root = fs::temp_directory_path() /
                ("cw-library-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(root));
    Sandbox cleanup{root};
    auto a = root / "project-a", b = root / "project-b";
    fs::create_directory(a);
    fs::create_directory(b);
    const auto expected = input_sha256("current");
    std::vector<Binding> bindings{{Kind::Symbol, "symbol", expected},
                                  {Kind::Footprint, "footprint", expected},
                                  {Kind::Padstack, "pad", expected},
                                  {Kind::Model, "case.step", expected}};
    for (const auto &entry : bindings) {
        std::ofstream(a / entry.relative) << "current";
        std::ofstream(b / entry.relative) << "current";
    }
    CHECK(audit({a, b}, bindings).empty());
    Asset asset{"eac2f40a-4aaf-475b-9966-dcb310f6846f", expected};
    Registry registry{{asset.uuid, a / "case.step"}};
    CHECK(resolve(asset, registry) == a / "case.step");
    fs::create_directory(a / "moved");
    auto stale_registry = registry;
    registry[asset.uuid] = a / "moved" / "new.step";
    fs::rename(a / "case.step", registry.at(asset.uuid));
    CHECK(resolve(asset, registry) == a / "moved" / "new.step");
    CHECK(resolve(asset, stale_registry, a / "moved") == registry.at(asset.uuid));
    CHECK_THROWS(resolve(asset, stale_registry, root));
    std::ofstream(registry.at(asset.uuid)) << "swapped";
    CHECK_THROWS(resolve(asset, registry));
    CHECK_THROWS(resolve(asset, registry, root));
    CHECK_THROWS(resolve(asset, stale_registry, a / "moved"));
    CHECK_THROWS(resolve(asset, {}));
    std::ofstream(b / "symbol") << "old";
    std::ofstream(a / "pad") << "old";
    std::ofstream(b / "footprint") << "old";
    auto drift = audit({a, b}, bindings);
    REQUIRE(drift.size() == 4);
    CHECK(drift[0].actual_sha256 == input_sha256("old"));
    CHECK(drift[1].actual_sha256.empty());
    CHECK(drift[2].expected.kind == Kind::Symbol);
    CHECK(drift[3].expected.kind == Kind::Footprint);
    CHECK_THROWS(audit({a}, {{Kind::Symbol, "../outside", expected}}));
}
} // namespace
