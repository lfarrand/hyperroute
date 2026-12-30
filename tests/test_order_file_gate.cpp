// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_order_check_panel.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>
#ifdef KR_TEST_ED25519
#include <openssl/evp.h>
#endif
#ifdef KR_HAS_IMGUI
#include "imgui.h"
#include "imgui_internal.h"
#endif

#include <algorithm>
#include <fstream>
#include <memory>
#include <random>
#include <stdexcept>

namespace {
using namespace kr;
namespace fs = std::filesystem;
constexpr auto stamp = "2026-12-30T11:00:00Z";

void write(const fs::path& path, std::string_view data) {
    fs::create_directories(path.parent_path());
    std::ofstream stream;
    stream.exceptions(std::ios::badbit | std::ios::failbit);
    stream.open(path, std::ios::binary);
    stream << data;
    stream.close();
}

std::string read(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    REQUIRE(stream);
    return {std::istreambuf_iterator<char>(stream), {}};
}

struct OrderFolder {
    fs::path root = fs::canonical(fs::temp_directory_path()) / ("order-test-" + std::to_string(std::random_device{}()));
    fs::path input = root / "stage", output = root / "order";
    OrderFolder() {
        REQUIRE(fs::create_directory(root));
        REQUIRE(fs::create_directory(input));
    }
    ~OrderFolder() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
    void put(const std::string& name, std::string_view data = "M02*\n") const { write(input / name, data); }
    void clean() const {
        CHECK_FALSE(fs::exists(output));
        for (const auto& entry : fs::directory_iterator(root)) CHECK(entry.path() == input);
    }
};

const OrderFile& row(const OrderFileGate& gate, std::string_view name) {
    for (const auto& file : gate.files())
        if (file.path == name) return file;
    throw std::logic_error("Missing review row");
}

void approve_all(OrderFileGate& gate) {
    for (const auto& file : gate.files())
        if (file.eligible()) gate.approve(file.path, "reviewed", stamp);
}

TEST_CASE("Order files start unchecked and partial export includes only reviewed bytes", "[order]") {
    OrderFolder dir;
    dir.put("design/bom.csv", "Ref,Value\r\nR1,1k\r\n");
    dir.put("cpl.csv", "private placement");
    dir.put("jobset-manifest.json", "{}");
    OrderFileGate gate(dir.input);
    REQUIRE(gate.files().size() == 3);
    for (const auto& file : gate.files()) CHECK_FALSE(file.approval);
    CHECK_THROWS(gate.export_approved_package(dir.output));
    CHECK_THROWS(gate.approve("missing", "", stamp));
    CHECK_THROWS(gate.approve("design/bom.csv", "note", ""));
    dir.clean();
    gate.approve("design/bom.csv", "check \"1k\"\nagain", stamp);
    auto& bom = row(gate, "design/bom.csv");
    REQUIRE(bom.approval);
    CHECK(bom.approval->sha256 == input_sha256(read(dir.input / bom.path)));
    CHECK(bom.preview == "Ref,Value\nR1,1k\n");
    OrderExportOptions options;
    options.release_jobset_sha256 = "bad";
    CHECK_THROWS(gate.export_approved_package(dir.output, options));
    options.release_jobset_sha256 = input_sha256("old");
    CHECK_THROWS(gate.export_approved_package(dir.output, options));
    const auto json = gate.export_approved_package(dir.output);
    CHECK(json == read(dir.output / order_manifest_name));
    CHECK(json.find(input_sha256("{}")) != json.npos);
    CHECK(json.find("cpl.csv") != json.npos);
    CHECK(json.find("private placement") == json.npos);
    CHECK(read(dir.output / bom.path) == read(dir.input / bom.path));
    CHECK_FALSE(fs::exists(dir.output / "cpl.csv"));
    CHECK(verify_approved_package(dir.output, json));
    CHECK_FALSE(verify_approved_package(dir.output, json, [](auto, const auto&) { return true; }));
    CHECK_THROWS(gate.export_approved_package(dir.output));
    CHECK_THROWS(gate.export_approved_package(dir.input / "out.zip"));
    CHECK_THROWS(gate.export_approved_package(dir.root / "missing" / "out"));
    CHECK(gate.export_approved_package(dir.root / "again") == json);
    gate.revoke("design/bom.csv");
    CHECK_FALSE(gate.blocker(false).empty());
    write(dir.output / ".surprise", "x");
    CHECK_FALSE(verify_approved_package(dir.output, json));
    fs::remove(dir.output / ".surprise");
    write(dir.output / bom.path, "Ref,Value\r\nR1,2k\r\n");
    CHECK_FALSE(verify_approved_package(dir.output, json));
    fs::remove(dir.output / bom.path);
    CHECK_FALSE(verify_approved_package(dir.output, json));
}

TEST_CASE("Inventory recognises fabrication and assembly job families", "[order]") {
    using C = OrderCategory;
    const std::map<std::string, C> kinds{
        {"board-F_Cu.gbr", C::Copper}, {"b.gtl", C::Copper}, {"b.g2", C::Copper},
        {"b-Edge_Cuts.gbr", C::Outline}, {"b.gko", C::Outline}, {"b.gts", C::Gerber},
        {"b.gbr", C::Gerber}, {"b.gbrjob", C::Manifest}, {"b.drl", C::Drill},
        {"b.xln", C::Drill}, {"b.d356", C::Netlist}, {"b-BOM.CSV", C::Bom},
        {"b-positions.csv", C::Placement}, {"cpl.csv", C::Placement}, {"board.xml", C::Ipc2581},
        {"odbpp-base/matrix/matrix", C::Odb}, {"odbpp-base/steps/pcb/eda/data", C::Odb},
        {"board.STP", C::Step}, {"board.step", C::Step}, {"top.svg", C::Drawing},
        {"drawing.pdf", C::Drawing}, {"audit/audit.json", C::Report}, {"release-manifest.json", C::Manifest}
    };
    OrderFolder dir;
    for (const auto& [name, category] : kinds) dir.put(name);
    dir.put("plot.gbr", "%TF.FileFunction,Copper,L1,Top*%");
    dir.put("edge.gbr", "%TF.FileFunction,Profile,NP*%");
    dir.put("mask-Cu.gbr", "%TF.FileFunction,Soldermask,Top*%");
    OrderFileGate gate(dir.input);
    for (const auto& [name, category] : kinds) CHECK(row(gate, name).category == category);
    CHECK(row(gate, "plot.gbr").category == C::Copper);
    CHECK(row(gate, "edge.gbr").category == C::Outline);
    CHECK(row(gate, "mask-Cu.gbr").category == C::Gerber);
    approve_all(gate);
    OrderExportOptions options;
    options.require_complete_fab_set = true;
    gate.revoke("b.g2");
    CHECK_THROWS(gate.export_approved_package(dir.output, options));
    gate.approve("b.g2", "", stamp);
    gate.revoke("b.xln");
    CHECK_THROWS(gate.export_approved_package(dir.output, options));
    gate.approve("b.xln", "", stamp);
    auto json = gate.export_approved_package(dir.output, options);
    CHECK(verify_approved_package(dir.output, json));
    fs::remove(dir.input / "b.drl");
    fs::remove(dir.input / "b.xln");
    OrderFileGate missing(dir.input);
    approve_all(missing);
    CHECK_THROWS(missing.export_approved_package(dir.root / "partial", options));
}

TEST_CASE("Changed, removed and substituted source files invalidate approval permanently", "[order]") {
    OrderFolder dir;
    dir.put("bom.csv", "old");
    dir.put("nested/b.drl");
    OrderFileGate gate(dir.input);
    approve_all(gate);
    SECTION("Same length replacement and deletion before exporting") {
        dir.put("bom.csv", "new");
        fs::remove(dir.input / "nested/b.drl");
        CHECK_THROWS(gate.export_approved_package(dir.output));
        for (const auto& file : gate.files()) {
            CHECK(file.drifted);
            CHECK_FALSE(file.approval);
        }
        dir.put("bom.csv", "old");
        CHECK_THROWS(gate.approve("bom.csv", "", stamp));
    }
    SECTION("Drift before clicking approve") {
        gate.revoke("bom.csv");
        dir.put("bom.csv", "new");
        CHECK_THROWS(gate.approve("bom.csv", "", stamp));
    }
    SECTION("Source changes after preflight while the host signs") {
        OrderExportOptions options;
        options.sign = [&](auto) {
            dir.put("nested/b.drl", "changed");
            return ReviewSignature{};
        };
        CHECK_THROWS(gate.export_approved_package(dir.output, options));
        CHECK(row(gate, "nested/b.drl").drifted);
    }
    SECTION("Signer failure never publishes") {
        OrderExportOptions options;
        options.sign = [](auto) -> ReviewSignature { throw std::runtime_error("No signing key"); };
        CHECK_THROWS(gate.export_approved_package(dir.output, options));
    }
#ifndef _WIN32
    SECTION("A directory link substituted after approval is refused even for identical bytes") {
        fs::rename(dir.input / "nested", dir.input / "other");
        fs::create_directory_symlink(dir.input / "other", dir.input / "nested");
        CHECK_THROWS(gate.export_approved_package(dir.output));
    }
#endif
    dir.clean();
}

TEST_CASE("Diff uses the approved inventory without inheriting any approval", "[order]") {
    OrderFolder dir;
    dir.put("bom.csv", "ref,value\nR1,1K\n");
    dir.put("top.gtl");
    dir.put("old.step");
    OrderFileGate before(dir.input);
    approve_all(before);
    OrderScanOptions options;
    options.previous_manifest_json = before.export_approved_package(dir.output);
    fs::remove(dir.input / "old.step");
    dir.put("bom.csv", "ref,value\nR1,2K\nR2,1K\n");
    dir.put("new.xln");
    OrderFileGate now(dir.input, options);
    REQUIRE(now.files().size() == 4);
    for (const auto& file : now.files()) CHECK_FALSE(file.approval);
    const auto& bom = row(now, "bom.csv");
    CHECK(bom.change == OrderChange::Modified);
    CHECK(bom.diff.ends_with("Line 2\n- R1,1K\n+ R1,2K\nLine 3\n+ R2,1K\n"));
    REQUIRE(bom.previous);
    CHECK(bom.previous->timestamp == stamp);
    CHECK(row(now, "top.gtl").change == OrderChange::Unchanged);
    CHECK(row(now, "old.step").change == OrderChange::Removed);
    CHECK(row(now, "new.xln").change == OrderChange::Added);
    CHECK_THROWS(now.approve("old.step", "", stamp));
    approve_all(now);
    CHECK(now.export_approved_package(dir.root / "updated").find("old.step") == std::string::npos);
    options.previous_manifest_json += " ";
    CHECK_THROWS(OrderFileGate(dir.input, options));
}

TEST_CASE("Classifications are exact, hidden and surprise files fail closed", "[order]") {
    OrderFolder dir;
    dir.put("b.garbage");
    CHECK_THROWS(OrderFileGate{dir.input});
    OrderScanOptions options;
    options.classifications["b.garbage"] = OrderCategory::Other;
    dir.put(".hidden/bom.csv", "secret");
    CHECK_THROWS(OrderFileGate(dir.input, options));
    options.classifications[".hidden/bom.csv"] = OrderCategory::Excluded;
    OrderFileGate gate(dir.input, options);
    CHECK_THROWS(gate.approve(".hidden/bom.csv", "x", stamp));
    approve_all(gate);
    auto json = gate.export_approved_package(dir.output);
    CHECK(verify_approved_package(dir.output, json));
    CHECK(json.find("secret") == json.npos);
    CHECK_THROWS(OrderFileGate(dir.input / ".." / "stage", options));
    CHECK_THROWS(gate.export_approved_package(dir.input / ".." / "other"));
    for (auto name : {"../bad", "/absolute", "a\\b", "a/./b", "NUL.csv", "b.", "unknown.csv",
                      "order-approval-manifest.json"}) {
        auto bad = options;
        bad.classifications[name] = OrderCategory::Other;
        CHECK_THROWS(OrderFileGate(dir.input, bad));
    }
#ifndef _WIN32
    fs::create_symlink(dir.input / "b.garbage", dir.input / "other.gtl");
    CHECK_THROWS(OrderFileGate(dir.input, options));
    fs::create_directory_symlink(dir.input, dir.root / "linked");
    CHECK_THROWS(OrderFileGate(dir.root / "linked", options));
    CHECK_THROWS(gate.export_approved_package(dir.root / "linked" / "sub"));
    fs::remove(dir.output / "b.garbage");
    fs::create_symlink(dir.input / "b.garbage", dir.output / "b.garbage");
    CHECK_FALSE(verify_approved_package(dir.output, json));
#endif
}

TEST_CASE("The final inventory cannot silently acquire files or stale exclusions", "[order]") {
    OrderFolder dir;
    dir.put("a.gtl");
    dir.put("a.gko");
    dir.put("a.drl");
    dir.put("b.drl");
    dir.put("jobset-manifest.json", "{}");
    OrderScanOptions scan;
    scan.classifications["b.drl"] = OrderCategory::Other;
    CHECK_THROWS(OrderFileGate(dir.input, scan));
    scan.classifications["b.drl"] = OrderCategory::Excluded;
    OrderFileGate gate(dir.input, scan);
    approve_all(gate);
    CHECK_FALSE(gate.blocker(true).empty());
    gate.revoke("jobset-manifest.json");
    SECTION("Even a recognised new file requires another inventory") {
        dir.put("c.drl");
        CHECK_THROWS(gate.export_approved_package(dir.output));
    }
    SECTION("Jobset link cannot silently describe an older release") {
        dir.put("jobset-manifest.json", "changed");
        CHECK_THROWS(gate.export_approved_package(dir.output));
    }
    SECTION("Attachments have to be identified even under known directories") {
        dir.put("odbpp/steps/pcb/unknown.tmp");
        CHECK_THROWS(OrderFileGate{dir.input});
    }
    SECTION("An explicit override cannot hide a stale approval after signing") {
        OrderExportOptions options;
        options.sign = [&](auto) {
            gate.revoke("a.gtl");
            return ReviewSignature{};
        };
        CHECK_THROWS(gate.export_approved_package(dir.output, options));
    }
    dir.clean();
}

TEST_CASE("Text previews preserve UTF-8 and reject malformed review metadata", "[order]") {
    OrderFolder dir;
    dir.put("bom.csv", "ref,value\nC1,10 µF\n");
    OrderFileGate gate(dir.input);
    CHECK_THROWS(gate.approve("bom.csv", "\xc0", stamp));
    CHECK_THROWS(gate.approve("bom.csv", "\xe0\x80\x80", stamp));
    CHECK_THROWS(gate.approve("bom.csv", "\xc2!", stamp));
    CHECK_THROWS(gate.approve("bom.csv", std::string("a\0b", 3), stamp));
    gate.approve("bom.csv", "10 µF", stamp);
    auto json = gate.export_approved_package(dir.output);
    CHECK(json.find("C1,10 µF") != json.npos);
    CHECK(verify_approved_package(dir.output, json));
}

TEST_CASE("Stored ZIP and directory share an exact independently verified manifest", "[order]") {
    OrderFolder dir;
    dir.put("nested/file.pdf", std::string("a\0b", 3));
    dir.put("bom.csv", "never approved");
    OrderFileGate gate(dir.input);
    gate.approve("nested/file.pdf", "ok", stamp);
    auto zip = dir.root / "approved.zip";
    const auto json = gate.export_approved_package(zip);
    REQUIRE(verify_approved_package(zip, json));
    CHECK(read(zip).find("never approved") == std::string::npos);
    CHECK(gate.export_approved_package(dir.output) == json);
    CHECK(gate.export_approved_package(dir.root / "second.ZIP") == json);
    CHECK(read(zip) == read(dir.root / "second.ZIP"));
    write(zip, read(zip) + "junk");
    CHECK_FALSE(verify_approved_package(zip, json));
    for (auto invalid : {"{}", "bad", R"({"manifest":null})", R"({"a":1,"a":2})"})
        CHECK_FALSE(verify_approved_package(dir.output, invalid));
    write(dir.output / order_manifest_name, json + "extra");
    CHECK_FALSE(verify_approved_package(dir.output, json));
}

TEST_CASE("Host signatures are mandatory on signed packages and cover the entire approval", "[order]") {
    OrderFolder dir;
    dir.put("bom.csv");
    OrderFileGate gate(dir.input);
    approve_all(gate);
    OrderExportOptions options;
    std::string signed_digest;
    options.sign = [&](std::string_view digest) {
        signed_digest = digest;
        return ReviewSignature{0xab, 0xcd};
    };
    auto json = gate.export_approved_package(dir.output, options);
    CHECK(signed_digest.size() == 64);
    ReviewVerifier verify = [&](auto digest, const auto& sig) {
        return digest == signed_digest && sig == ReviewSignature{0xab, 0xcd};
    };
    CHECK_FALSE(verify_approved_package(dir.output, json));
    CHECK(verify_approved_package(dir.output, json, verify));
    OrderScanOptions scan;
    scan.previous_manifest_json = json;
    CHECK_THROWS(OrderFileGate(dir.input, scan));
    scan.verify_previous = verify;
    CHECK(OrderFileGate(dir.input, scan).files().front().change == OrderChange::Unchanged);
    json.at(json.find("\"ed25519\":\"") + 11) = 'f';
    write(dir.output / order_manifest_name, json);
    CHECK_FALSE(verify_approved_package(dir.output, json, verify));
}

#ifdef KR_TEST_ED25519
TEST_CASE("Ed25519 host callbacks sign the exact canonical digest", "[order]") {
    std::array<unsigned char, 32> seed{7, 8, 9};
    std::unique_ptr<EVP_PKEY, decltype(&EVP_PKEY_free)> key(
        EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed.data(), seed.size()), EVP_PKEY_free);
    REQUIRE(key);
    auto context = [] {
        return std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)>(EVP_MD_CTX_new(), EVP_MD_CTX_free);
    };
    OrderExportOptions options;
    options.sign = [&](std::string_view digest) {
        auto ctx = context();
        REQUIRE(ctx);
        REQUIRE(EVP_DigestSignInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1);
        ReviewSignature signature{};
        auto n = signature.size();
        REQUIRE(EVP_DigestSign(ctx.get(), signature.data(), &n,
                               reinterpret_cast<const unsigned char*>(digest.data()), digest.size()) == 1);
        REQUIRE(n == signature.size());
        return signature;
    };
    ReviewVerifier verify = [&](std::string_view digest, const ReviewSignature& signature) {
        auto ctx = context();
        REQUIRE(ctx);
        REQUIRE(EVP_DigestVerifyInit(ctx.get(), nullptr, nullptr, nullptr, key.get()) == 1);
        return EVP_DigestVerify(ctx.get(), signature.data(), signature.size(),
                                reinterpret_cast<const unsigned char*>(digest.data()), digest.size()) == 1;
    };
    OrderFolder dir;
    dir.put("board.gtl");
    OrderFileGate gate(dir.input);
    approve_all(gate);
    auto json = gate.export_approved_package(dir.output, options);
    CHECK(verify_approved_package(dir.output, json, verify));
    CHECK(gate.export_approved_package(dir.root / "replay", options) == json);
    auto pos = json.find("\"ed25519\":\"") + 11;
    json.at(pos) = json.at(pos) == '0' ? '1' : '0';
    write(dir.output / order_manifest_name, json);
    CHECK_FALSE(verify_approved_package(dir.output, json, verify));
}
#endif

TEST_CASE("Order panel presents the previous review, filters and detects live drift", "[order]") {
    OrderFolder dir;
    dir.put("bom.csv", "ref\nR1");
    dir.put("cpl.csv");
    OrderFileGate old(dir.input);
    approve_all(old);
    OrderScanOptions scan;
    scan.previous_manifest_json = old.export_approved_package(dir.output);
    dir.put("bom.csv", "ref\nR2");
    GuiOrderCheckPanel panel(dir.input, scan);
    CHECK(panel.selected == "bom.csv");
    CHECK(panel.output.require_complete_fab_set);
    panel.gate.approve("bom.csv", "check", stamp);
#ifdef KR_HAS_IMGUI
    auto* context = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1500, 960};
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    ImGuiID export_button = 0, rescan_button = 0;
    auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({1400, 880});
        ImGui::Begin("Order");
        ImGui::PushID(&panel);
        export_button = ImGui::GetID("Export Approved Package...");
        rescan_button = ImGui::GetID("Rescan and clear approvals");
        ImGui::PopID();
        draw_order_check_panel(panel, {});
        ImGui::End();
        ImGui::Render();
    };
    frame();
    // Drive the same widgets as keyboard navigation without depending on pixel positions.
    auto activate = [&](ImGuiID id) {
        ImGui::ActivateItemByID(id);
        frame();
        frame();
    };
    const auto table = context->Tables.GetByIndex(0)->ID;
    const auto checkbox = ImHashStr("##approve", 0, ImHashStr("bom.csv", 0, table));
    activate(ImHashStr("Preview", 0, ImHashStr("cpl.csv", 0, table)));
    CHECK(panel.selected == "cpl.csv");
    activate(checkbox);
    CHECK_FALSE(row(panel.gate, "bom.csv").approval);
    activate(checkbox);
    CHECK(row(panel.gate, "bom.csv").approval);
    const auto path = (dir.root / "panel.zip").string();
    REQUIRE(path.size() < panel.destination.size());
    std::copy(path.begin(), path.end(), panel.destination.begin());
    activate(export_button);
    CHECK_FALSE(fs::exists(path));
    panel.filter[0] = 'B';
    panel.output.require_complete_fab_set = false;
    frame();
    activate(export_button);
    CHECK(verify_approved_package(path, panel.exported_manifest));
    activate(export_button);
    CHECK_FALSE(panel.message.empty());
    CHECK(panel.exported_manifest.empty());
    dir.put("bom.csv", "new");
    panel.next_check = 0;
    frame();
    CHECK(row(panel.gate, "bom.csv").drifted);
    CHECK_FALSE(row(panel.gate, "bom.csv").approval);
    activate(rescan_button);
    CHECK_FALSE(row(panel.gate, "bom.csv").drifted);
    CHECK(row(panel.gate, "bom.csv").preview == "new");
    ImGui::DestroyContext(context);
#else
    draw_order_check_panel(panel, {});
#endif
}
}  // namespace
