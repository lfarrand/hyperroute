// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/export_redaction.hpp"

#include "kr/ecxml_thermal_cfd.hpp"
#include "kr/idx_exchange.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>

namespace {
using namespace kr::disclosure;
using kr::input_sha256;
constexpr auto job = R"({"schema_version":1,"outputs":[{"id":"public","format":"bom","variants":[""],"layers":[]}]})";
constexpr auto proof = "jobset-manifest.json";
const Polygon area{{100, 100}, {400, 100}, {400, 400}, {100, 400}};
const Polygon secret{{151, 155}, {183, 170}, {192, 247}};

Design board() {
    return {{{"Edge.Cuts", "", "", false, {{0, 0}, {900, 0}, {900, 800}, {0, 800}}},
             {"F.Cu", "ZETA_BUS", "", true, {{600, 5}, {610, 7}, {612, 20}}},
             {"B.Cu", "ALPHA_BUS", "", true, {{620, 5}, {630, 7}, {632, 20}}},
             {"In2.Cu", "BURIED_NET", "", true, {{670, 5}, {680, 7}, {682, 20}}},
             {"F.Cu", "SECURE_DATA", "", true, secret},
             {"Body", "", "", false, {{160, 140}, {172, 158}, {173, 200}}, 975},
             {"Body", "", "", false, {{730, 55}, {750, 60}, {760, 75}}, 830}},
            {{"U77", "", "INTERNAL_MPN", "47.50", "PrivateSupply", "secret memo", false, "MaskedValue",
              false, secret},
             {"R6", "", "PN102", "31.95", "PartsCorp", "lab note", false, "10k", false,
              {{650, 90}, {720, 95}, {720, 130}}}}};
}

Profile policy(Recipient r = Recipient::FabHouse) {
    auto p = profile(r);
    p.black_boxes.push_back(area);
    return p;
}

Manifest rules() {
    return {{"ProjectPhoenix"}, {"ZETA_BUS", "SECURE_DATA"}, {"In2.Cu"}, {"INTERNAL_MPN"}, {secret}};
}

void all_formats(Profile& p) {
    p.formats = {Format::Step, Format::Idx, Format::Ecxml, Format::Ipc2581, Format::Bom, Format::Json};
}

TEST_CASE("Each recipient gets only the approved files and public shapes", "[export-redaction]") {
    for (auto r : {Recipient::FabHouse, Recipient::ThermalCFD, Recipient::EnclosureMCAD,
                   Recipient::ExternalPartner}) {
        CAPTURE(static_cast<int>(r));
        auto p = policy(r);
        auto d = board();
        const auto m = rules();
        const auto defaults = release_jobset(d, p, m, job);
        CHECK(defaults.size() == p.formats.size() + 1);
        CHECK(defaults.contains("board.xml") == (r == Recipient::FabHouse));
        CHECK(defaults.contains("thermal.ecxml") == (r == Recipient::ThermalCFD));
        CHECK(defaults.contains("outline.step") == (r == Recipient::EnclosureMCAD));
        CHECK(defaults.contains("bom.csv") == (r == Recipient::ExternalPartner));
        all_formats(p);
        PrivateLedger ledger;
        const auto files = release_jobset(d, p, m, job, &ledger);
        REQUIRE(files.size() == 7);
        const auto cert = verify_jobset(files, d, p, m, job);
        REQUIRE(cert.zero_leakage_verified);
        CHECK(cert.json == files.at(proof));
        CHECK(cert.json.find("\"zero_leakage_verified\":true") != std::string::npos);
        CHECK(cert.json.find(input_sha256(job)) != std::string::npos);
        for (const auto& [name, bytes] : files) {
            CAPTURE(name);
            if (name != proof) CHECK(cert.json.find(input_sha256(bytes)) != std::string::npos);
            for (const auto* token : {"ZETA_BUS", "ALPHA_BUS", "BURIED_NET", "In2.Cu", "SECURE_DATA", "U77",
                                      "INTERNAL_MPN", "47.50", "PrivateSupply", "secret memo", "MaskedValue",
                                      "31.95", "PartsCorp", "lab note", "PN102", "10k", "151.,155.", "160.,140.",
                                      "x=\"151\"", "x=\"160\"", "975.))"})
                CHECK(bytes.find(token) == std::string::npos);
        }
        const auto idx = kr::read_idx_xml(files.at("outline.idx"));
        bool keepout = false;
        for (const auto& [id, item] : idx.items) {
            keepout |= item.kind == kr::IdxKind::Keepout;
            for (const auto& point : item.points) {
                CHECK(point.x != 151000);
                CHECK(point.x != 160000);
            }
        }
        CHECK(keepout);
        CHECK(files.at("bom.csv") == "reference,mpn\nR6,\n");
        CHECK(files.at("thermal.ecxml").find("Keepout") != std::string::npos);
        const bool bodies = p.mechanical.contains("Body");
        CHECK((files.at("outline.step").find(".,830.))") != std::string::npos) == bodies);
        CHECK((files.at("thermal.ecxml").find("height=\"830\"") != std::string::npos) == bodies);
        if (r == Recipient::FabHouse) {
            CHECK(ledger.aliases == std::map<std::string, std::string>{{"ALPHA_BUS", "NET_0001"},
                                                                       {"ZETA_BUS", "NET_0002"}});
            CHECK(files.at("board.xml").find("NET_0002") != std::string::npos);
        } else {
            CHECK(ledger.aliases.empty());
        }
        CHECK(release_jobset(d, p, m, job) == files);
        std::reverse(d.features.begin(), d.features.end());
        std::reverse(d.parts.begin(), d.parts.end());
        CHECK(release_jobset(d, p, m, job) == files);
    }
}

TEST_CASE("Reject each disclosure even if the sender updates the artifact digest", "[export-redaction]") {
    auto p = policy();
    all_formats(p);
    const auto d = board();
    const auto m = rules();
    const auto original = release_jobset(d, p, m, job);
    const std::map<std::string, std::string> geometry{
        {"outline.step", "#71=CARTESIAN_POINT('',(151.,155.,0.));#72=CARTESIAN_POINT('',(183.,170.,0.));"
                         "#73=CARTESIAN_POINT('',(192.,247.,0.));#74=POLYLINE('',(#71,#72,#73,#71));"},
        {"board.xml", R"(<Polygon layer="F.Cu"><Point x="151" y="155"/><Point x="183" y="170"/><Point x="192" y="247"/></Polygon>)"},
        {"thermal.ecxml", "<Polygon>151,155 183,170 192,247</Polygon>"},
        {"outline.idx", R"(<f:Description>{"points":[[151000,155000],[183000,170000],[192000,247000]]}</f:Description>)"},
        {"bom.csv", "X1,\"151,155 183,170 192,247\"\n"},
        {"metadata.json", "[[151,155],[183,170],[192,247]]"},
        {proof, "[[151,155],[183,170],[192,247]]"}};
    for (const auto& [name, bytes] : original) {
        const std::vector<std::string> leaks{"ZETA_BUS", "secret memo", "In2.Cu", "INTERNAL_MPN",
            "<!-- s E c R e t\tMeMo -->", "net=\"&#x5a;ETA_BUS\"", "%49n2.Cu", "\\u005aETA_BUS",
            "\\X2\\005A004500540041005F004200550053\\X0\\", "PROJECTphoenix", geometry.at(name)};
        for (const auto& leak : leaks) {
            CAPTURE(name, leak);
            auto files = original;
            files.at(name) += leak;
            if (name != proof) {
                auto& report = files.at(proof);
                report.replace(report.find(input_sha256(bytes)), 64, input_sha256(files.at(name)));
            }
            const auto result = verify_jobset(files, d, p, m, job);
            CHECK_FALSE(result.zero_leakage_verified);
            CHECK(result.json.find("\"zero_leakage_verified\":false") != std::string::npos);
            CHECK(result.json.find("secret memo") == std::string::npos);
        }
        auto missing = original;
        missing.erase(name);
        CHECK_FALSE(verify_jobset(missing, d, p, m, job).zero_leakage_verified);
    }
    auto extra = original;
    extra["ZETA_BUS.txt"] = "private";
    CHECK_FALSE(verify_jobset(extra, d, p, m, job).zero_leakage_verified);
    CHECK_FALSE(verify_jobset(original, d, p, m, "another job").zero_leakage_verified);
    auto changed = d;
    changed.parts.front().internal_notes += "!";
    CHECK_FALSE(verify_jobset(original, changed, p, m, job).zero_leakage_verified);
    auto updated = m;
    updated.forbidden.insert("unrelated");
    CHECK_FALSE(verify_jobset(original, d, p, updated, job).zero_leakage_verified);
    p.mechanical.insert("Unused");
    CHECK_FALSE(verify_jobset(original, d, p, m, job).zero_leakage_verified);
}

TEST_CASE("Scan the rendered text and certificate before release", "[export-redaction]") {
    auto p = policy();
    p.allow_public_mpn = p.allow_public_value = true;
    p.formats.insert(Format::Bom);
    auto d = board();
    const auto files = release_jobset(d, p, rules(), job);
    CHECK(files.at("bom.csv") == "reference,mpn,value\nR6,PN102,10k\n");
    for (auto token : {"p N\t102", "p\xC2\xA0" "N102", "p\xE2\x80\x89" "N102", "p%C2%A0N102", "p\\u2009N102", "P&#78;102", "P&#x4e;102", "%2550N102", "P\\u004e102",
                       "P\\X\\4e102", "P\\x4e102", "\\X2\\0050004E\\X0\\102", "P\\X4\\0000004e\\X0\\102",
                       "\\X2\\FFFF\\X0\\", "\\X2\\005A", "policy_sha256", "jobset-manifest.json", "  \t "}) {
        auto m = rules();
        m.forbidden.insert(token);
        PrivateLedger ledger;
        CHECK_THROWS_AS(release_jobset(d, p, m, job, &ledger), std::invalid_argument);
        CHECK(ledger.aliases.empty());
    }
    d.parts.back().restricted_value = d.parts.back().restricted_mpn = true;
    CHECK(release_jobset(d, p, rules(), job).at("bom.csv") == "reference,mpn,value\nR6,,\n");
    d.parts.back().internal_notes = "N E T_0001";
    CHECK_THROWS_AS(release_jobset(d, p, rules(), job), std::invalid_argument);
}

TEST_CASE("Protected areas remove crossings, contact and full containment", "[export-redaction]") {
    auto d = board();
    auto p = policy();
    p.black_boxes.push_back({{500, 500}, {600, 500}, {500, 600}});
    for (const Polygon& shape : std::vector<Polygon>{
             {{40, 150}, {450, 150}, {450, 170}, {40, 170}},
             {{40, 50}, {100, 100}, {30, 80}},
             {{50, 50}, {460, 50}, {460, 480}, {50, 480}},
             {{510, 510}, {520, 510}, {520, 520}}}) {
        d.features.push_back({"F.Cu", "TRACE", "", true, shape});
    }
    d.features.push_back({"F.Cu", "PUBLIC_NET", "", true, {{570, 570}, {590, 570}, {590, 590}}});
    p.anonymize = false;
    const auto files = release_jobset(d, p, rules(), job);
    CHECK(files.at("board.xml").find("TRACE") == std::string::npos);
    CHECK(files.at("board.xml").find("PUBLIC_NET") != std::string::npos);
    CHECK(files.at("metadata.json") == "{\"outlines\":6}\n");
    CHECK(files.at("board.xml").find("ZETA_BUS") == std::string::npos);
    d.parts.back().group = "hidden";
    p.black_box_groups.insert("hidden");
    p.formats.insert(Format::Bom);
    CHECK(release_jobset(d, p, rules(), job).at("bom.csv") == "reference,mpn\n");
}

TEST_CASE("A named envelope also hides untagged geometry", "[export-redaction]") {
    auto p = profile(Recipient::EnclosureMCAD);
    all_formats(p);
    p.copper.insert("F.Cu");
    p.black_box_groups.insert("core");
    auto d = board();
    d.features[4].group = "c O r E";
    auto m = rules();
    const auto files = release_jobset(d, p, m, job);
    CHECK(files.at("outline.step").find(".,975.))") == std::string::npos);
    CHECK(files.at("bom.csv").find("U77") == std::string::npos);
    p.recipient = Recipient::ThermalCFD;
    CHECK_FALSE(verify_jobset(files, d, p, m, job).zero_leakage_verified);
    m.restricted_layers.insert("Body");
    CHECK_THROWS_AS(release_jobset(d, p, m, job), std::invalid_argument);
}

TEST_CASE("Apply encoded restrictions before the final scan", "[export-redaction]") {
    auto p = policy();
    all_formats(p);
    p.anonymize = false;
    p.allow_public_mpn = true;
    p.copper.insert("In2.Cu");
    auto m = rules();
    m.secret_nets = {"z EtA_bUs"};
    m.restricted_layers = {"%49N2.CU"};
    m.secret_bom.insert("pn 102");
    const auto files = release_jobset(board(), p, m, job);
    CHECK(files.at("board.xml").find("In2.Cu") == std::string::npos);
    CHECK(files.at("board.xml").find("ALPHA_BUS") != std::string::npos);
    CHECK(files.at("board.xml").find("NET_0001") != std::string::npos);
    CHECK(files.at("board.xml").find("x=\"0.600\" y=\"-0.005\"") != std::string::npos);
    CHECK(files.at("bom.csv") == "reference,mpn\nR6,\n");
}

TEST_CASE("Reject incomplete policies and ambiguous geometry", "[export-redaction]") {
    auto d = board();
    auto p = policy();
    auto invalid = [&](const Profile& bad) {
        CHECK_THROWS_AS(release_jobset(d, bad, rules(), job), std::invalid_argument);
        CHECK_FALSE(verify_jobset({}, d, bad, rules(), job).zero_leakage_verified);
    };
    invalid({});
    auto bom_only = profile(Recipient::Custom);
    bom_only.formats = {Format::Bom};
    CHECK(release_jobset(d, bom_only, rules(), job).size() == 2);
    auto with_empty_group = p;
    with_empty_group.black_box_groups.insert(" ");
    invalid(with_empty_group);
    auto bad_recipient = p;
    bad_recipient.recipient = static_cast<Recipient>(-1);
    invalid(bad_recipient);
    auto no_outputs = p;
    no_outputs.formats = {Format::Json};
    invalid(no_outputs);
    Profile empty;
    empty.formats.insert(Format::Step);
    invalid(empty);
    CHECK_THROWS_AS(release_jobset(d, p, rules(), ""), std::invalid_argument);
    CHECK_THROWS_AS(release_jobset(d, p, rules(), "   "), std::invalid_argument);
    for (const Polygon& shape : std::vector<Polygon>{{}, {{1, 2}, {1, 2}, {3, 4}},
            {{0, 0}, {1, 1}, {2, 2}}, {{0, 0}, {2, 2}, {2, 0}, {0, 2}},
            {{std::numeric_limits<int>::min(), 0}, {2, 0}, {1, 3}}}) {
        auto bad = p;
        bad.black_boxes.push_back(shape);
        invalid(bad);
    }
    p.mechanical.insert("F.Cu");
    invalid(p);
    p = policy();
    p.black_box_groups.insert("absent");
    invalid(p);
    p = policy();
    p.formats.insert(Format::Bom);
    d.parts.back().body.clear();
    invalid(p);
    d = board();
    d.parts.back().ref = d.parts.front().ref;
    invalid(p);
    d = board();
    d.features[2].net = "nEt_0001";
    p.anonymize = false;
    invalid(p);
    d = board();
    d.features.front().height_um = -1;
    invalid(p);
    d = board();
    d.features[1].outline = {{192, 247}, {183, 170}, {151, 155}, {192, 247}};
    p.black_boxes.clear();
    invalid(p);
}

TEST_CASE("The ECXML reader sees only approved package envelopes", "[export-redaction]") {
    using Exchange = kr::EcxmlThermalHandoff;
    const Exchange exchange("board bytes");
    Exchange::Model model;
    model.length = 0.1;
    model.width = 0.08;
    model.height = 0.05;
    model.wall = 0.001;
    model.wall_k = 90;
    model.inlet = model.outlet = {0.003, 0.003, 0.05, 0.03, 1, 0};
    model.pcb_x = model.pcb_y = model.pcb_z = 0.005;
    model.pcb_length = 0.0009;
    model.pcb_width = 0.0008;
    model.layers = {{0.0001, 0.625}, {0.0015, 0}};
    Exchange::Package device;
    device.ref = "R6";
    device.zone = "PrivateZone";
    device.x = 0.00565;
    device.y = 0.00509;
    device.z = 0.0066;
    device.w = 0.00007;
    device.l = 0.00004;
    device.h = 0.00083;
    device.r_jb = device.r_jc = 5;
    device.tj_max_c = 110;
    device.branches = {{0, 3, 5}};
    device.pads = {{0.001, 3}};
    model.packages.push_back(device);
    device.ref = "U77";
    device.x = 0.00515;
    device.y = 0.00515;
    model.packages.push_back(device);
    auto d = board();
    d.parts.back().body = {{650, 90}, {720, 90}, {720, 130}, {650, 130}};
    d.features.back().outline = d.parts.back().body;
    d.thermal = ThermalSource{"board bytes", exchange.export_ecxml(model)};
    auto p = policy(Recipient::ThermalCFD);
    CHECK_THROWS_AS(release_jobset(d, p, rules(), job), std::invalid_argument);
    p.public_conductivity_mw_per_mk = 1200;
    auto m = rules();
    m.forbidden.insert("PrivateZone");
    const auto files = release_jobset(d, p, m, job);
    const auto& xml = files.at("thermal.ecxml");
    CHECK(xml.find("U77") == xml.npos);
    CHECK(xml.find("PrivateZone") == xml.npos);
    CHECK(xml.find("0.625") == xml.npos);
    const auto clean = exchange.parse_ecxml(xml);
    REQUIRE(clean.packages.size() == 1);
    CHECK(clean.packages.front().ref == "P1");
    CHECK(clean.packages.front().branches.empty());
    CHECK(clean.packages.front().pads.empty());
    REQUIRE(clean.layers.size() == 1);
    CHECK(clean.k_fr4 == 1.2);
    CHECK(verify_jobset(files, d, p, m, job).zero_leakage_verified);
    auto bad = files;
    bad.at("thermal.ecxml") = d.thermal->ecxml;
    CHECK_FALSE(verify_jobset(bad, d, p, m, job).zero_leakage_verified);
    // Check the order after removal of the private package.
    auto pair = d;
    auto second = model.packages.front();
    second.ref = "C5";
    second.x = 0.00575;
    model.packages.push_back(second);
    pair.thermal->ecxml = exchange.export_ecxml(model);
    auto part = d.parts.back();
    part.ref = second.ref;
    for (auto& [x, y] : part.body) x += 100;
    pair.parts.push_back(part);
    pair.features.push_back({"Body", "", "", false, part.body, 830});
    const auto two = release_jobset(pair, p, m, job);
    const auto ordered = exchange.parse_ecxml(two.at("thermal.ecxml"));
    REQUIRE(ordered.packages.size() == 2);
    CHECK(ordered.packages[0].x == second.x);
    CHECK(ordered.packages[1].x == model.packages.front().x);
    std::reverse(model.packages.begin(), model.packages.end());
    pair.thermal->ecxml = exchange.export_ecxml(model);
    CHECK(release_jobset(pair, p, m, job).at("thermal.ecxml") == two.at("thermal.ecxml"));
    d.features.back().height_um++;
    CHECK_THROWS_AS(release_jobset(d, p, m, job), std::invalid_argument);
    d.parts.back().body.front().first++;
    CHECK_THROWS_AS(release_jobset(d, p, m, job), std::invalid_argument);
}
}  // namespace
