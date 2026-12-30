// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_multiboard_systems_page.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <fstream>

#ifdef KR_HAS_IMGUI
#include <imgui.h>
#endif

namespace {
namespace fs = std::filesystem;
namespace eco = kr::multiboard_eco;
using Page = kr::GuiMultiboardSystemsPage;
using Status = Page::Status;
using Group = kr::AssemblyGroup;

void replace(std::string& s, const std::string& from, const std::string& to) {
    const auto i = s.rfind(from);
    REQUIRE(i != std::string::npos);
    s.replace(i, from.size(), to);
}

void save(const fs::path& file, const std::string& data) {
    std::ofstream output(file, std::ios::binary);
    output << data;
    output.close();
    REQUIRE(output.good());
}

std::string footprint(const std::string& ref) {
    return "(footprint \"Lib:Socket\" (layer \"F.Cu\") (at 0 0) (uuid \"" + ref + "\") (path \"/" + ref +
           "\") (property \"Reference\" \"" + ref + R"(")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "VCC"))
        (pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net 2 "DATA"))))";
}

std::string board(const std::string& parts) {
    return R"((kicad_pcb (version 20260101) (generator "fixture")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal)) (variants (variant (name "RevB")))
        (net 1 "VCC") (net 2 "DATA"))" +
           parts + ")";
}

const std::string base = R"({
  "schema_version":1,"root":"A","units":"mm","clearance_mm":0.25,"rails":{"V":3.3,"W":5},
  "boards":{
    "A":{"pcb":"A.pcb","revision":"shaA","variant":"",
         "transform":[[0,0,0],[1,0,0],[0,1,0],[0,0,1]],"solids":{
         "pcb":[{"min":[-5,-5,-1],"max":[5,5,0]}],
         "J1":[{"min":[-1,-1,0],"max":[1,1,4],"mating":true}]}},
    "B":{"pcb":"B.pcb","revision":"shaB","variant":"RevB","solids":{
         "pcb":[{"min":[-5,-5,0],"max":[5,5,1]}],
         "J2":[{"min":[-1,-1,-4],"max":[1,1,0],"mating":true}]}}},
  "mates":{"AB":{
    "kind":"mezzanine","mapping":"direct","engagement_mm":[1,3],"seat_mm":2,"lateral_mm":0.1,"angular_deg":1,
    "a":{"board":"A","ref":"J1","origin":[0,0,4],"axis":[0,0,1],"key":[0,1,0],"pin1":[0,1,0],
         "pins":[{"pad":"1","role":"supply","rail":"V"},{"pad":"2","role":"passive"}]},
    "b":{"board":"B","ref":"J2","origin":[0,0,-4],"axis":[0,0,-1],"key":[0,1,0],"pin1":[0,1,0],
         "pins":[{"pad":"1","role":"supply","rail":"V"},{"pad":"2","role":"passive"}]}}}
})";

struct Fixture {
    fs::path dir = fs::temp_directory_path() /
                   ("kr-systems-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::string manifest = base;
    std::string a = board(footprint("J1")), b = board(footprint("J2")), c = board(footprint("J4"));
    Page page;

    Fixture() { REQUIRE(fs::create_directory(dir)); }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    void third() {
        b = board(footprint("J2") + footprint("J3"));
        replace(manifest, R"("J2":[)", R"("J3":[{"min":[-1,-1,1],"max":[1,1,5],"mating":true}],"J2":[)");
        replace(manifest, R"("boards":{)", R"("boards":{
            "C":{"pcb":"C.pcb","revision":"shaC","variant":"","solids":{
            "pcb":[{"min":[-5,-5,0],"max":[5,5,1]}],
            "J4":[{"min":[-1,-1,-4],"max":[1,1,0],"mating":true}]}},)");
        auto second = manifest.substr(manifest.find(R"("AB":)"));
        replace(second, R"("AB")", R"("BC")");
        replace(second, R"("B","ref":"J2")", R"("C","ref":"J4")");
        replace(second, R"("A","ref":"J1")", R"("B","ref":"J3")");
        replace(second, "[0,0,4]", "[0,0,5]");
        replace(manifest, "}\n}", "," + second);
    }

    void write() {
        auto json = manifest;
        for (const auto& [id, bytes] : std::map<std::string, std::string>{{"A", a}, {"B", b}, {"C", c}}) {
            if (json.find("sha" + id) == std::string::npos) continue;
            save(dir / (id + ".pcb"), bytes);
            replace(json, "sha" + id, kr::input_sha256(bytes));
        }
        save(dir / "kr_multiboard.json", json);
    }

    void load() {
        write();
        page.load(dir);
    }

    eco::Edit edit() const {
        const auto& pin = page.continuity().at(1).a;
        auto s = page.signal(pin);
        s.local_net_name = s.system_net_name = "SYNC";
        return {pin.endpoint, s};
    }
};

bool has(const std::vector<std::string>& list, const std::string& item) {
    return std::find(list.begin(), list.end(), item) != list.end();
}

} // namespace

TEST_CASE_METHOD(Fixture, "System roster resolves live bytes, variants and verified seated transforms",
                 "[systems]") {
    load();
    REQUIRE(page.diagnostic().empty());
    REQUIRE(page.roster().size() == 2);
    CHECK(page.roster()[0].live_sha256 == kr::input_sha256(a));
    CHECK(page.roster()[1].variant == "RevB");
    CHECK(page.roster()[1].revision == Page::Revision::Current);
    CHECK(page.roster()[1].connectors == 1);
    CHECK(page.roster()[0].findings == 0);
    bool opened = false;
    Page::OpenBoard open = [&](const fs::path& file, const Page::Board& row) {
        opened = true;
        CHECK(file == fs::canonical(dir / "B.pcb"));
        CHECK(row.id == "B");
    };
    CHECK(page.open_board("B", open));
    CHECK(opened);
    CHECK_FALSE(page.open_board("C", open));
    CHECK_FALSE(page.open_board("B", {}));
    REQUIRE(page.mates().size() == 1);
    const auto& m = page.mates()[0];
    CHECK(m.badge == Page::Badge::Pass);
    CHECK(m.engagement_mm == 2);
    CHECK(m.low_mm == 1);
    CHECK(m.high_mm == 3);
    CHECK(m.gap_mm == 2);
    CHECK(m.margin_mm == 1.75);
    REQUIRE(page.continuity().size() == 2);
    CHECK(page.continuity()[0].b.voltage == 3.3);
    CHECK(page.continuity()[0].findings.empty());
    CHECK(page.signal(page.continuity()[1].a).local_net_name == "DATA");
    REQUIRE(page.assembly());
    CHECK(page.assembly()->instances().back().assembled.origin.z == 6);
    CHECK(page.frame().markers.empty());
    CHECK_FALSE(page.frame().triangles.empty());
    const auto scene = page.assembly()->scene_json();
    const auto snapshot = page.system();
    page.load(dir);
    CHECK(page.assembly()->scene_json() == scene);
    CHECK(page.system() == snapshot);
}

TEST_CASE_METHOD(Fixture, "Explode, ghost, section and camera controls preserve the verified pose", "[systems]") {
    third();
    load();
    REQUIRE(page.assembly());
    const auto& scene = *page.assembly();
    CHECK(scene.view().spread_pct == 0);
    CHECK(scene.instances().back().assembled.origin.z == 13);
    CHECK(page.frame().guides.empty());
    page.set_spread(100);
    CHECK(scene.display_transform(0).origin.z == -15);
    CHECK(scene.display_transform(1).origin.z == -15);
    CHECK(page.frame().guides.size() == 2);
    CHECK_THROWS(page.set_spread(101));
    CHECK(scene.view().spread_pct == 100);
    page.set_camera(Page::Camera::Top);
    CHECK(scene.view().camera_pose.elevation_deg == 90);
    page.set_camera(Page::Camera::Side);
    CHECK(scene.view().camera_pose.azimuth_deg == 0);
    page.set_camera(Page::Camera::Front);
    CHECK(scene.view().camera_pose.azimuth_deg == -90);
    page.set_camera(Page::Camera::Iso);
    CHECK(scene.view().camera_pose.elevation_deg == 30);
    page.set_group(Group::Connector, false, 1);
    CHECK(page.frame().guides.empty());
    page.set_group(Group::InternalPcb, true, 0.35);
    CHECK(page.frame().triangles.at(0).opacity == 0.35);
    page.set_cutaway(true);
    CHECK_FALSE(page.frame().sections.empty());
    page.set_cutaway(false);
    CHECK_FALSE(scene.view().clip_plane);
    page.set_spread(0);
    CHECK(scene.display_transform(0).origin.z == 0);
}

TEST_CASE_METHOD(Fixture, "Clearance marks only audited bodies and distinguishes adjacent pairs", "[systems]") {
    third();
    manifest.replace(manifest.find("[-5,-5,0]"), 9, "[-5,-5,-1.875]");
    load();
    REQUIRE(page.mates().size() == 2);
    CHECK(page.mates()[0].badge == Page::Badge::Pass);
    CHECK(page.mates()[1].badge == Page::Badge::Fail);
    CHECK(page.mates()[1].gap_mm == 0.125);
    CHECK(page.mates()[1].margin_mm == -0.125);
    CHECK(page.roster()[0].findings == 0);
    CHECK(page.roster()[1].findings == 1);
    REQUIRE(page.frame().markers.size() == 1);
    CHECK(page.frame().markers[0].first == "B.J3");
    CHECK(page.frame().markers[0].second == "C.pcb");
    page.set_spread(100);
    CHECK(page.frame().markers.at(0).gap_mm == 0.125);
    CHECK(page.preview_eco({edit()}) == Status::invalid_snapshot);
}

TEST_CASE_METHOD(Fixture, "Bad geometry remains unassessed and misalignment is measurable", "[systems]") {
    SECTION("free translation") {
        replace(manifest, R"("seat_mm":2,)", "");
        load();
        CHECK(page.diagnostic() == "free_translation");
        CHECK(page.mates()[0].badge == Page::Badge::Unassessed);
        CHECK_FALSE(page.assembly());
        CHECK(page.frame().triangles.empty());
    }
    SECTION("fixed spacer") {
        replace(manifest, R"("variant":"RevB")",
                R"("variant":"RevB","transform":[[1,0,6],[1,0,0],[0,1,0],[0,0,1]])");
        load();
        CHECK(page.mates()[0].lateral_mm == 1);
        CHECK(has(page.mates()[0].findings, "lateral"));
        CHECK(page.mates()[0].badge == Page::Badge::Fail);
    }
    SECTION("convex shell") {
        replace(manifest, R"("min":[-5,-5,0],"max":[5,5,1])",
                R"("vertices":[[-5,-5,0],[5,-5,0],[0,5,0],[0,0,1]],"faces":[[0,2,1],[0,1,3],[1,2,3],[2,0,3]])");
        load();
        REQUIRE(page.assembly());
        CHECK(page.assembly()->instances().back().pieces.at(0).vertices.size() == 4);
    }
}

TEST_CASE_METHOD(Fixture, "Mapped signals, roles and supplies follow the physical connections", "[systems]") {
    SECTION("mirrored") {
        replace(manifest, "direct", "mirrored_row");
        load();
        CHECK(page.continuity().at(0).b.path == "B.J2.2");
        CHECK(has(page.continuity()[0].findings, "net mismatch / short"));
        CHECK(page.roster()[0].findings == 2);
    }
    SECTION("aliases") {
        replace(manifest, R"("variant":"RevB")", R"("variant":"RevB","signals":{"DATA":"OTHER"})");
        load();
        CHECK(page.signal(page.continuity().at(1).b).system_net_name == "OTHER");
        CHECK(has(page.continuity()[1].findings, "net mismatch / short"));
    }
    SECTION("indirect rail conflict") {
        third();
        replace(manifest, R"("rail":"V")", R"("rail":"W")");
        load();
        CHECK(has(page.continuity().at(0).findings, "rail short"));
        CHECK(page.continuity().at(2).b.voltage == 5);
        CHECK(page.roster()[1].connectors == 2);
    }
    SECTION("logic limits") {
        replace(manifest, R"("passive")", R"("input","min_v":0,"max_v":3.3,"high_v":2)");
        replace(manifest, R"("passive")", R"("output","low_v":0,"high_v":5)");
        load();
        CHECK(has(page.continuity().at(1).findings, "voltage mismatch"));
    }
    SECTION("missing role") {
        replace(manifest, R"(,"role":"passive")", "");
        load();
        CHECK(has(page.continuity().at(1).findings, "unknown role"));
    }
    SECTION("unconnected pad") {
        replace(b, R"((net 2 "DATA"))", "");
        load();
        CHECK(has(page.continuity().at(1).findings, "open"));
    }
    SECTION("unequal contact counts") {
        replace(b, R"((pad "2" smd rect (at 2 0) (size 1 1) (layers "F.Cu") (net 2 "DATA")))", "");
        replace(manifest, R"(,{"pad":"2","role":"passive"})", "");
        load();
        CHECK(has(page.mates()[0].findings, "pin_count"));
        REQUIRE(page.continuity().size() == 3);
        for (const auto& wire : page.continuity()) CHECK(has(wire.findings, "open"));
    }
}

TEST_CASE_METHOD(Fixture, "ECO review covers every board and publishes only on confirmation", "[systems]") {
    third();
    load();
    const auto before = page.system();
    CHECK(page.apply_eco(true) == Status::invalid_snapshot);
    CHECK(page.undo_eco() == Status::invalid_snapshot);
    REQUIRE(page.preview_eco({edit()}) == Status::ok);
    REQUIRE(page.preview());
    const auto changes = page.preview()->patches();
    REQUIRE(changes.size() == 3);
    CHECK(changes[0].board_id == "A");
    CHECK(changes[1].board_id == "B");
    CHECK(changes[1].changes.size() == 2);
    CHECK(changes[2].board_id == "C");
    CHECK(page.system() == before);
    CHECK(page.apply_eco(false) == Status::cancelled);
    CHECK_FALSE(page.preview());
    CHECK(page.system() == before);
    REQUIRE(page.preview_eco({edit()}) == Status::ok);
    CHECK(page.preview()->patches() == changes);
    REQUIRE(page.apply_eco(true) == Status::ok);
    CHECK(page.can_undo());
    CHECK_FALSE(page.preview());
    CHECK(page.signal(page.continuity()[3].b).system_net_name == "SYNC");
    CHECK(page.system().boards.at("C").revision == 1);
    CHECK(page.system().boards.at("B").snapshot_sha256 == changes[1].result_sha256);
    REQUIRE(page.undo_eco() == Status::ok);
    CHECK_FALSE(page.can_undo());
    CHECK(page.system() == before);
    auto bad = edit();
    bad.endpoint.pin = 7;
    CHECK(page.preview_eco({bad}) == Status::invalid_pin);
    CHECK(page.apply_eco(true) == Status::invalid_snapshot);
    CHECK(page.system() == before);
}

TEST_CASE_METHOD(Fixture, "Every source revision binds the preview, confirmation and undo", "[systems]") {
    third();
    load();
    const auto before = page.system();
    SECTION("board changed before review") {
        save(dir / "B.pcb", b + "\n");
        CHECK(page.preview_eco({edit()}) == Status::conflict_hold);
        CHECK(page.roster()[1].revision == Page::Revision::Drifted);
        page.load(dir);
        CHECK(page.roster()[1].revision == Page::Revision::Drifted);
        CHECK(page.roster()[1].live_sha256 == kr::input_sha256(b + "\n"));
        CHECK(page.roster()[2].revision == Page::Revision::Current);
        CHECK(page.mates()[0].badge == Page::Badge::Unassessed);
        CHECK(page.preview_eco({}) == Status::conflict_hold);
    }
    SECTION("board disappeared") {
        fs::remove(dir / "A.pcb");
        page.load(dir);
        CHECK(page.roster()[0].revision == Page::Revision::Missing);
        CHECK_FALSE(page.open_board("A", [](const auto&, const auto&) {}));
        CHECK_FALSE(page.diagnostic().empty());
    }
    SECTION("stale undo") {
        REQUIRE(page.preview_eco({edit()}) == Status::ok);
        REQUIRE(page.apply_eco(true) == Status::ok);
        const auto after = page.system();
        save(dir / "B.kicad_pro", "{}");
        CHECK(page.undo_eco() == Status::conflict_hold);
        CHECK(page.system() == after);
    }
    SECTION("stale approval") {
        REQUIRE(page.preview_eco({edit()}) == Status::ok);
        SECTION("other board") {
            save(dir / "C.pcb", c + " ");
        }
        SECTION("project manifest") {
            save(dir / "kr_multiboard.json", "{}");
        }
        SECTION("companion project") {
            save(dir / "A.kicad_pro", "{}");
        }
        CHECK(page.apply_eco(true) == Status::conflict_hold);
        CHECK(page.system() == before);
    }
}

TEST_CASE_METHOD(Fixture, "Manifest confinement rejects traversal and link escapes", "[systems]") {
    SECTION("missing manifest") {
        CHECK_THROWS(page.load(dir));
    }
    SECTION("invalid JSON") {
        save(dir / "kr_multiboard.json", "{");
        CHECK_THROWS(page.load(dir));
    }
    SECTION("parent segment even when destination is local") {
        replace(manifest, "A.pcb", "boards/../A.pcb");
        CHECK_THROWS(load());
    }
    SECTION("absolute path") {
        replace(manifest, "A.pcb", "/A.pcb");
        CHECK_THROWS(load());
    }
    SECTION("embedded zero") {
        replace(manifest, "A.pcb", "A.pcb\\u0000other");
        CHECK_THROWS(load());
    }
#ifndef _WIN32
    SECTION("broken intermediate link") {
        fs::create_symlink("absent", dir / "leaf");
        replace(manifest, "A.pcb", "leaf/A.pcb");
        CHECK_THROWS(load());
    }
    SECTION("escaped directory") {
        fs::create_directory_symlink(dir.parent_path(), dir / "other");
        replace(manifest, "B.pcb", "other/B.pcb");
        CHECK_THROWS(load());
    }
    SECTION("symlinked manifest") {
        fs::create_symlink("absent", dir / "kr_multiboard.json");
        CHECK_THROWS(page.load(dir));
    }
    SECTION("internal link revalidated at confirmation") {
        fs::create_symlink("B.pcb", dir / "copy.pcb");
        replace(manifest, "B.pcb", "copy.pcb");
        load();
        REQUIRE(page.preview_eco({edit()}) == Status::ok);
        fs::remove(dir / "copy.pcb");
        fs::create_symlink("absent", dir / "copy.pcb");
        CHECK(page.apply_eco(true) == Status::conflict_hold);
        CHECK_THROWS(page.load(dir));
    }
#endif
}

TEST_CASE_METHOD(Fixture, "Board orientation and mapping are taken from the verified mate", "[systems]") {
    SECTION("explicit pin map") {
        replace(manifest, R"("direct")", R"("explicit_table","table":{"1":"2","2":"1"})");
        load();
        CHECK(page.continuity().at(1).b.path == "B.J2.1");
        CHECK(page.system().mates.at("AB").pin_map == std::vector<std::size_t>{2, 1});
    }
    SECTION("right angle and card edge") {
        replace(manifest, "[0,0,-4]", "[4,0,0]");
        replace(manifest, "[0,0,-1]", "[1,0,0]");
        replace(manifest, "[-1,-1,-4]", "[0,-1,-1]");
        replace(manifest, "[1,1,0]", "[4,1,1]");
        replace(manifest, "[-5,-5,0]", "[-1,-5,-5]");
        replace(manifest, "[5,5,1]", "[0,5,5]");
        replace(manifest, "mezzanine", "right_angle");
        load();
        CHECK(page.mates().at(0).badge == Page::Badge::Pass);
        replace(manifest, "right_angle", "card_edge");
        load();
        CHECK(page.mates().at(0).badge == Page::Badge::Pass);
        CHECK(page.assembly()->instances().back().assembled.x.z == -1);
        replace(manifest, "card_edge", "coplanar");
        replace(manifest, "[0,0,4]", "[-4,0,0]");
        replace(manifest, R"("axis":[0,0,1])", R"("axis":[-1,0,0])");
        replace(manifest, "[-1,-1,0]", "[-4,-1,-1]");
        replace(manifest, "[1,1,4]", "[0,1,1]");
        replace(manifest, "[-5,-5,-1]", "[0,-5,-5]");
        replace(manifest, "[5,5,0]", "[1,5,5]");
        load();
        CHECK(page.mates().at(0).badge == Page::Badge::Pass);
    }
    SECTION("fixed engagement interval and reverse derivation") {
        replace(manifest, R"("root":"A")", R"("root":"B")");
        replace(manifest, R"("transform":[[0,0,0],[1,0,0],[0,1,0],[0,0,1]],)", "");
        replace(manifest, R"("variant":"RevB")",
                R"("variant":"RevB","transform":[[0,0,6],[1,0,0],[0,1,0],[0,0,1]])");
        replace(manifest, R"([1,3],"seat_mm":2)", "[2,2]");
        load();
        CHECK(page.mates()[0].badge == Page::Badge::Pass);
        CHECK(page.assembly()->instances().front().assembled.origin.z == 0);
    }
}

#ifdef KR_HAS_IMGUI
TEST_CASE_METHOD(Fixture, "ImGui renders a system, a reviewed ECO, collisions and missing files", "[systems]") {
    struct Context {
        Context() { ImGui::CreateContext(); }
        ~Context() { ImGui::DestroyContext(); }
    } context;
    auto& io = ImGui::GetIO();
    io.DisplaySize = {1280, 1800};
    io.IniFilename = nullptr;
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsAlpha8(&pixels, &width, &height);
    const auto theme = kr::gui_theme_tokens(kr::GuiThemeId::Dark);
    auto render = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Systems");
        kr::draw_multiboard_systems_page(page, theme);
        ImGui::End();
        ImGui::Render();
        CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);
    };
    load();
    page.set_spread(100);
    render();
    REQUIRE(page.preview_eco({edit()}) == Status::ok);
    render();
    REQUIRE(page.apply_eco(true) == Status::ok);
    render();
    replace(manifest, "0.25", "2.5");
    load();
    render();
    fs::remove(dir / "A.pcb");
    page.load(dir);
    render();
}
#endif

TEST_CASE_METHOD(Fixture, "An explicit two-pin swap propagates to both contacts and rolls back", "[systems]") {
    for (int i = 0; i < 2; ++i) replace(manifest, R"("role":"supply","rail":"V")", R"("role":"passive")");
    load();
    const auto baseline = page.system();
    const auto& first = page.continuity().at(0);
    const auto& second = page.continuity().at(1);
    REQUIRE(page.preview_eco({{first.b.endpoint, page.signal(second.b)},
                              {second.b.endpoint, page.signal(first.b)}}) == Status::ok);
    REQUIRE(page.preview()->patches().size() == 2);
    CHECK(page.preview()->patches()[0].changes.size() == 2);
    REQUIRE(page.apply_eco(true) == Status::ok);
    CHECK(page.signal(first.a).system_net_name == "DATA");
    CHECK(page.signal(second.a).system_net_name == "VCC");
    REQUIRE(page.undo_eco() == Status::ok);
    CHECK(page.system() == baseline);
}

TEST_CASE_METHOD(Fixture, "Variant omissions and physical reversals never give a false clean stack", "[systems]") {
    SECTION("unfitted connector") {
        replace(b, R"((property "Reference" "J2"))",
                R"((property "Reference" "J2") (variant (name "RevB") (dnp yes)))");
        load();
        CHECK_FALSE(page.assembly());
        CHECK_FALSE(page.diagnostic().empty());
        CHECK(page.mates().at(0).badge == Page::Badge::Unassessed);
    }
    SECTION("reversed row") {
        replace(manifest, R"("pin1":[0,1,0])", R"("pin1":[0,-1,0])");
        load();
        CHECK(page.mates().at(0).pin1_deg == 180);
        CHECK(page.continuity().at(0).b.path == "B.J2.2");
        CHECK(has(page.mates()[0].findings, "pin1"));
    }
    SECTION("touch at zero clearance") {
        replace(manifest, "0.25", "0");
        replace(manifest, "[-5,-5,0]", "[-5,-5,-2]");
        load();
        CHECK(page.mates().at(0).badge == Page::Badge::Fail);
        REQUIRE(page.frame().markers.size() == 1);
        CHECK(page.frame().markers[0].gap_mm == 0);
    }
}
