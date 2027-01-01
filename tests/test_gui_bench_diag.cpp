// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "assisted_fixture.hpp"
#include "gui_bench_diag.hpp"
#include "gui_png.hpp"
#include "imgui_internal.h"
#include "kr/gui_enclosure_studio.hpp"
#include "kr/gui_local_ai_panel.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "test_environment.hpp"
#include <catch2/catch_test_macros.hpp>
#include <fstream>
#include <random>
#include <sstream>
#include <thread>

namespace {
using namespace kr;
using namespace kr::assisted_fixture;
using namespace kr::gui_ai;
using namespace kr::bench_diag;
namespace fs = std::filesystem;

struct Bench {
    fs::path root = fs::temp_directory_path() / ("bench825-" + std::to_string(std::random_device{}()));
    fs::path png = root / "scan.png", csv = root / "scope.csv";
    GuiDocument doc;
    GuiSchematicEditor editor;
    GuiEnclosureStudio studio;
    GuiGhostReview review{doc, editor, studio};
    GuiPcb view;
    GhostDesign base;
    std::string net, image, marks = "0.5 5 0 0 10 10 80 0 50 10 80 50 50 35 0 50 10 35 20 20 20 20 ";
    Bench() {
        REQUIRE(fs::create_directory(root));
        const auto sch = root / "lab.kicad_sch";
        const auto pcb = root / "lab.kicad_pcb";
        base.schematic = sheet(true);
        std::ofstream(sch, std::ios::binary) << base.schematic;
        editor.open(sch);
        const auto& part = editor.netlist().components.at(0);
        net = part.pins.at(0).net_name;
        REQUIRE_FALSE(net.empty());
        base.pcb = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (setup (stackup
    (layer "F.Cu" (type "copper")(thickness 0.035))
    (layer "dielectric 1" (type "core")(thickness 1.53)(epsilon_r 4.2))
    (layer "B.Cu" (type "copper")(thickness 0.035))))
 (gr_rect (start 10 10) (end 50 35) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
 (footprint "Resistor" (layer "F.Cu") (at 20 20) (path "PATH")
  (property "Reference" "R1" (at 0 -2) (layer "F.SilkS") (hide yes))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "SIGNAL"))
  (pad "2" smd rect (at 0 1.4) (size 1 1) (layers "F.Cu") (net "RETURN")))
 (footprint "Load" (layer "F.Cu") (at 30 20)
  (property "Reference" "U3" (at 0 -2) (layer "F.SilkS") (hide yes))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "SIGNAL")))
 (segment (start 20 20) (end 30 20) (width 0.21) (layer "F.Cu") (net "SIGNAL"))
))pcb";
        base.pcb = replace(base.pcb, "PATH", part.path);
        base.pcb = replace(base.pcb, "RETURN", part.pins.at(1).net_name);
        while (base.pcb.find("SIGNAL") != std::string::npos) base.pcb = replace(base.pcb, "SIGNAL", net);
        std::ofstream(pcb, std::ios::binary) << base.pcb;
        std::ofstream(root / "lab.kicad_pro") << project().project_json;
        doc.open(pcb);
        view.load(doc.snapshot(), true);
        REQUIRE(review.snapshot() == base);
        std::vector<std::uint8_t> rgba(81 * 51 * 4, 255);
        rgba[(20 * 81 + 30) * 4 + 1] = 0;
        std::string error;
        REQUIRE(gui_write_png_rgba(png.string(), 81, 51, rgba.data(), 81 * 4, error));
        std::ifstream file(png, std::ios::binary);
        image.assign(std::istreambuf_iterator<char>(file), {});
    }
    ~Bench() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void thermal() const {
        std::ofstream out(png.string() + ".bench");
        out << input_sha256(image) << " thermal F.Cu " << marks << "25 30\n";
        for (int i = 0; i < 81 * 51; ++i) out << (i == 20 * 81 + 30 ? 110 : 20) << ' ';
    }
    void signal(std::string data, std::string meta) const {
        std::ofstream(csv, std::ios::binary) << data;
        std::ofstream(csv.string() + ".bench") << input_sha256(data) << ' ' << meta;
    }
};

TEST_CASE_METHOD(Bench, "A thermal drop maps to a live trace and a verified private Rev B copy",
                 "[bench825]") {
    thermal();
    BenchReview session;
    session.load(png, doc, editor, review);
    const auto& out = session.result();
    REQUIRE(out.registration);
    CHECK(out.registration->max_residual_mm <= .5);
    REQUIRE(out.findings.size() == 1);
    const auto& f = out.findings[0];
    CHECK(f.kind == Kind::HotCopper);
    CHECK(norm(f.mm - Vec2{25, 20}) < 1e-9);
    CHECK(f.target.net == net);
    CHECK(f.target.ref == "R1");
    REQUIRE(session.focus(0));
    CHECK(session.probe().focus()->net == net);
    REQUIRE(out.fallback_mode == FallbackMode::DeterministicGeometryPhysics);
    const auto edit = session.edit(0, review);
    REQUIRE(edit);
    CHECK(edit->replacement.find("(width 0.231000)") != std::string::npos);
    auto p = project();
    p.paths.clear();
    review.check(*edit, p, turn(base));
    INFO(review.message());
    REQUIRE(review.preview()->can_accept());
    CHECK(review.preview()->delta().drc_after == 0);
    CHECK(review.reject());
    CHECK(review.snapshot().sha256() == base.sha256());
    review.check(*edit, p, turn(base));
    REQUIRE(review.accept());
    CHECK_FALSE(session.current(review));
    CHECK_FALSE(session.edit(0, review));
    const auto applied = review.snapshot();
    CHECK(applied.pcb == edit->replacement);
    if (const auto dir = krtest::environment("KR_BENCH_ARTIFACTS")) {
        for (auto [name, bytes] : {std::pair{"before", base.pcb}, {"after", applied.pcb}}) {
            std::ofstream(fs::path(*dir) / (std::string(name) + ".kicad_pcb"), std::ios::binary) << bytes;
            std::ofstream(fs::path(*dir) / (std::string(name) + ".kicad_pro")) << p.project_json;
        }
    }
    REQUIRE(review.undo());
    CHECK(review.snapshot() == base);
    CHECK(review.snapshot().sha256() == base.sha256());
    CHECK_FALSE(review.undo());
}

TEST_CASE_METHOD(Bench, "A dropped capture must agree with both open documents", "[bench825]") {
    BenchReview session;
    SECTION("A shifted mark retains its residual and blocks all findings") {
        marks = replace(marks, "20 20 20 20", "29 20 20 20");
        thermal();
        session.load(png, doc, editor, review);
        REQUIRE(session.result().registration);
        const auto& r = *session.result().registration;
        CHECK(r.status == RegistrationStatus::Misaligned);
        CHECK(r.max_residual_mm > .5);
        CHECK(std::isfinite(r.max_residual_mm));
        CHECK(session.result().findings.empty());
    }
    SECTION("Wrong hash or board point") {
        marks = replace(marks, "20 20 20 20", "20 20 21 20");
        thermal();
        REQUIRE_THROWS(session.load(png, doc, editor, review));
        std::ofstream(png, std::ios::app) << "x";
        REQUIRE_THROWS(session.load(png, doc, editor, review));
    }
    SECTION("Bridge and tombstone") {
        std::ofstream(png.string() + ".bench")
            << input_sha256(image) << " optical F.Cu " << marks
            << "bridge 19 19 21 23.8\ntombstone 19 19 21 23.8\nreversed 19 19 21 "
               "21\n";
        session.load(png, doc, editor, review);
        REQUIRE(session.result().findings.size() == 2);
        CHECK(session.result().findings[0].kind == Kind::Bridge);
        CHECK(session.result().findings[1].kind == Kind::Tombstone);
        REQUIRE(session.focus(0, true));
        CHECK(session.probe().focus()->net != net);
        CHECK_FALSE(session.edit(0, review));
    }
    SECTION("Scan in probe coordinates") {
        signal("x_mm,y_mm,field_dbuv_m,freq_mhz\n0,5,72,200\n", "field F.Cu 30 20 90 40");
        session.load(csv, doc, editor, review);
        REQUIRE(session.result().findings.size() == 1);
        CHECK(norm(session.result().findings[0].mm - Vec2{25, 20}) < 1e-9);
    }
    SECTION("Scope and TDR") {
        const auto trace = " F.Cu 0 " + net;
        signal("time_s,voltage_v\n0,0\n1e-9,3.3\n2e-9,4\n3e-9,3\n4e-9,3.7\n5e-9,3\n",
               "scope" + trace + " 0 3.3 5");
        session.load(csv, doc, editor, review);
        REQUIRE(session.result().findings.size() == 1);
        CHECK(session.result().findings[0].kind == Kind::Ringing);
        CHECK_FALSE(session.edit(0, review));
        CHECK(session.result().findings[0].target.net == net);
        signal("distance_mm,z_ohm\n0,50\n5,40\n", "distance" + trace + " 4 50 15 -1");
        BenchReview tdr;
        tdr.load(csv, doc, editor, review);
        REQUIRE(tdr.result().findings.size() == 1);
        REQUIRE(tdr.edit(0, review));
        CHECK(tdr.edit(0, review)->replacement.find("0.189000") != std::string::npos);
        signal("time_s,z_ohm\n0,50\n5e-11,70\n", "time" + trace + " 4 50 15 -1");
        BenchReview timed;
        timed.load(csv, doc, editor, review);
        CHECK(timed.result().findings.at(0).target.net == net);
    }
}
using namespace ai_worker_proto;
TEST_CASE_METHOD(Bench, "Only indices of measured findings can leave the vision worker", "[bench825]") {
    thermal();
    BenchReview session;
    session.load(png, doc, editor, review);
    std::atomic_bool cancel{false};
    const auto request = [&](std::string text) {
        ai_vlm::VisionStream stream;
        stream.id = "bench";
        stream.send = [&](const Request& r) { CHECK(r.op == Operation::infer_vision); };
        stream.read = [&](auto) {
            Response r;
            r.id = stream.id;
            r.event = text.empty() ? Event::done : Event::token;
            r.token = std::exchange(text, {});
            return r;
        };
        return BenchReview::inspect(stream, cancel, png, input_sha256(image), input_sha256(base.pcb),
                                    {10000, 10000, 50000, 35000}, session.result().findings);
    };
    CHECK(request("[0]") == std::vector<std::size_t>{0});
    for (auto text : {"[0,1]", "[0,-1]", "[0.5]", "U1", "[{\"net\":\"FAKE\"}]", "[[3,4]]"})
        CHECK(request(text).empty());
    cancel = true;
    CHECK(request("[0]").empty());
}

TEST_CASE_METHOD(Bench, "The local panel accepts a drop and opens the two live probes", "[bench825]") {
    auto* ctx = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1440, 920};
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    GuiLocalAiPanel panel;
    panel.bind_review(review);
    panel.set_schematic(editor);
    panel.sync(doc, view);
    std::optional<BoardSearchHit> hit;
    auto frame = [&] {
        ImGui::NewFrame();
        panel.render(doc, view, hit, GuiThemeId::Dark, 40, true);
        ImGui::Begin("PCB");
        panel.pins(view, {0, 0});
        ImGui::End();
        ImGui::Render();
    };
    thermal();
    panel.drop(png);
    frame();
    auto press = [&](const char* label) {
        auto* window = ImGui::FindWindowByName("Local copilot");
        REQUIRE(window);
        window->IDStack.push_back(window->GetID(0));
        ImGui::ActivateItemByID(window->GetID(label));
        window->IDStack.pop_back();
        frame();
    };
    INFO(panel.status());
    press("Probe PCB and schematic");
    CHECK(ImGui::FindWindowByName("Bench cross-probe"));
    press("Review Rev B trace width");
    CHECK(review.reject());
    signal("distance_mm,z_ohm\n0,50\n2,72\n", "distance F.Cu 0 " + net + " 4 50 15 -1");
    panel.drop(csv);
    frame();
    signal("x_mm,y_mm,field_dbuv_m,freq_mhz\n25,20,72,200\n", "field F.Cu 0 0 0 40");
    panel.drop(csv);
    frame();
    signal("time_s,voltage_v\n0,0\n1e-9,3.3\n2e-9,4\n3e-9,3\n", "scope F.Cu 0 " + net + " 0 3.3 5");
    panel.drop(csv);
    frame();
    std::ofstream(png.string() + ".bench")
        << input_sha256(image) << " optical F.Cu " << marks << "bridge 19 19 21 23.8\n";
    panel.drop(png);
    frame();
    press("Probe second pad");
    ImGui::DestroyContext(ctx);
}

TEST_CASE_METHOD(Bench, "A sandboxed mtmd worker reads the bench PNG", "[.live-bench]") {
    const auto dir = krtest::environment("KR_BENCH_PACK");
    REQUIRE(dir);
    thermal();
    VisionPack pack;
    pack.executable = KR_NATIVE_WORKER;
    pack.scratch = root;
    pack.model.op = Operation::load_model;
    pack.model.pack_path = (fs::path(*dir) / "SmolVLM-256M-Instruct-Q8_0.gguf").string();
    pack.model.sha256 = "2a31195d3769c0b0fd0a4906201666108834848db768af11de1d2cef7cd35e65";
    pack.model.context_size = 8192;
    pack.projector.op = Operation::load_vision;
    pack.projector.mmproj_path = (fs::path(*dir) / "mmproj-SmolVLM-256M-Instruct-f16.gguf").string();
    pack.projector.expected_sha256 = "0802360aca1748f112ea510b8ff277c65b1361c8ef30ed89b83c9c7a60d08e96";
    Worker worker(pack.executable, false);
    REQUIRE_FALSE(worker.caps.fixture);
    REQUIRE(worker.caps.mtmd);
    REQUIRE(worker.caps.sandbox_enforced);
    local_ai_manager::Manifest manifest;
    manifest.files = {{"mmproj-SmolVLM-256M-Instruct-f16.gguf", pack.projector.expected_sha256},
                      {"SmolVLM-256M-Instruct-Q8_0.gguf", pack.model.sha256}};
    worker.load(*dir, manifest);
    CHECK(worker.loaded());
    CHECK(worker.vision(pack.executable, root).executable.empty());
    std::atomic_bool cancel{false};
    auto incomplete = pack;
    incomplete.projector.mmproj_path = (root / "absent.gguf").string();
    CHECK_FALSE(incomplete.open(cancel).send);
    auto stream = pack.open(cancel);
    REQUIRE(stream.send);
    auto receive = stream.read;
    bool done = false;
    std::string text;
    stream.read = [&](auto timeout) {
        auto r = receive(timeout);
        if (r && r->event == Event::error) FAIL(r->error);
        if (r && r->event == Event::token) text += r->token;
        if (r && r->event == Event::done) done = !r->cancelled;
        return r;
    };
    BenchReview session;
    session.load(png, doc, editor, review);
    const auto rows = BenchReview::inspect(stream, cancel, png, input_sha256(image), input_sha256(base.pcb),
                                           {10000, 10000, 50000, 35000}, session.result().findings);
    REQUIRE(done);
    CHECK_FALSE(text.empty());
    for (auto i : rows) CHECK(i == 0);
}
TEST_CASE_METHOD(Bench, "A scope plot can replace a fitted series link on a private sheet", "[bench825]") {
    base.schematic = replace(base.schematic, "\"10k\"", "\"0R\"");
    std::ofstream(root / "lab.kicad_sch", std::ios::binary) << base.schematic;
    editor.open(root / "lab.kicad_sch");
    std::ofstream(png.string() + ".bench")
        << input_sha256(image) << " scope F.Cu 0 " << net
        << " 0 3.3 "
           "5\ntime_s,voltage_v\n0,0\n1e-9,3.3\n2e-9,4\n3e-9,3\n4e-9,3.7\n5e-9,"
           "3\n";
    BenchReview session;
    session.load(png, doc, editor, review);
    REQUIRE(session.result().findings.size() == 1);
    const auto proposal = session.edit(0, review);
    REQUIRE(proposal);
    CHECK(proposal->domain == GhostDomain::Schematic);
    CHECK(proposal->replacement == replace(base.schematic, "\"0R\"", "\"10\""));
    auto p = project();
    p.paths.clear();
    review.check(*proposal, p, turn(base));
    INFO(review.message());
    REQUIRE(review.preview()->can_accept());
    REQUIRE(review.accept());
    CHECK(review.snapshot().schematic == proposal->replacement);
    REQUIRE(review.undo());
    CHECK(review.snapshot() == base);
}

TEST_CASE_METHOD(Bench,
                 "A PCB and sheet identity mismatch removes both the finding "
                 "and the proposal",
                 "[bench825]") {
    thermal();
    const auto path = root / "lab.kicad_pcb";
    std::ofstream(path, std::ios::binary) << replace(base.pcb, "(path \"/", "(path \"/invalid");
    doc.open(path);
    BenchReview session;
    session.load(png, doc, editor, review);
    CHECK(session.result().findings.empty());
    CHECK(session.result().proposals.empty());
}

TEST_CASE_METHOD(Bench, "An absent vision pack cannot change a measured result", "[bench825]") {
    thermal();
    BenchReview session;
    VisionPack unavailable;
    unavailable.executable = KR_NATIVE_WORKER;
    session.load(png, doc, editor, review, unavailable);
    while (session.pending()) {
        session.poll();
        std::this_thread::yield();
    }
    CHECK(session.result().fallback_mode == FallbackMode::DeterministicGeometryPhysics);
    REQUIRE(session.result().findings.size() == 1);
    CHECK_FALSE(session.result().findings[0].corroborated);
    CHECK(session.edit(0, review));
}

TEST_CASE_METHOD(Bench, "Three bench replays match with one and four workers", "[bench825]") {
    thermal();
    auto run = [&] {
        GuiDocument local;
        local.open(root / "lab.kicad_pcb");
        GuiSchematicEditor sheet_editor;
        sheet_editor.open(root / "lab.kicad_sch");
        GuiEnclosureStudio enclosure;
        GuiGhostReview ghost(local, sheet_editor, enclosure);
        BenchReview session;
        session.load(png, local, sheet_editor, ghost);
        const auto& result = session.result();
        return std::pair{result.registration->residuals_mm,
                         input_sha256(result.proposals.at(0).patch.operations +
                                      session.edit(0, ghost).value().replacement)};
    };
    const auto expected = run();
    for (int i = 0; i < 3; ++i) {
        for (int threads : {1, 4}) {
            std::vector<std::future<decltype(run())>> jobs;
            for (int j = 0; j < threads; ++j) jobs.push_back(std::async(std::launch::async, run));
            for (auto& job : jobs) CHECK(job.get() == expected);
        }
    }
}
} // namespace

namespace {
TEST_CASE_METHOD(Bench, "Vision receives measured units and rejects incomplete replies", "[bench825]") {
    thermal();
    BenchReview session;
    session.load(png, doc, editor, review);
    const auto& hot = session.result().findings.at(0);
    std::vector<Finding> rows;
    for (auto kind : {Kind::Impedance, Kind::Overshoot, Kind::Field, Kind::Bridge, Kind::Tombstone,
                      Kind::Reversed, Kind::Missing}) {
        auto& f = rows.emplace_back();
        f.target = hot.target;
        f.kind = kind;
        f.mm = hot.mm;
    }
    rows[0].z_ohm = 68;
    rows[0].distance_mm = 5;
    rows[1].overshoot_percent = 20;
    rows[2].field_dbuv_m = 71;
    rows[3].other = hot.target;
    rows[3].other->pin = "2";
    rows[3].other->net = editor.netlist().components.at(0).pins.at(1).net_name;

    ai_vlm::VisionStream worker;
    worker.id = "bench";
    std::atomic_bool cancel{false};
    worker.send = [&](const Request& request) {
        const auto decoded = decode_request(encode(request));
        for (auto expected : {"68 ohm at 5 mm", "20 percent overshoot", "71 dBuV/m", "bridge to R1.2",
                              "tombstone", "reversed", "missing"})
            CHECK(decoded.geometry_context.find(expected) != std::string::npos);
    };
    auto run = [&] {
        return BenchReview::inspect(worker, cancel, png, input_sha256(image), input_sha256(base.pcb),
                                    {10000, 10000, 50000, 35000}, rows);
    };
    Response reply;
    reply.event = Event::done;
    reply.id = "different";
    worker.read = [&](auto) { return reply; };
    CHECK(run().empty());
    reply.id = worker.id;
    reply.cancelled = true;
    CHECK(run().empty());
    worker.timeout = std::chrono::milliseconds(0);
    CHECK(run().empty());
    editor.new_schematic();
    CHECK_FALSE(session.current(review));
    CHECK_FALSE(session.edit(0, review));
}

TEST_CASE_METHOD(Bench, "A measured step outside the selected copper fill identifies a return gap",
                 "[bench825]") {
    const auto path = root / "lab.kicad_pcb";
    const auto pcb = replace(base.pcb, "(segment", R"pcb(
 (zone (net "GND") (layer "B.Cu")
  (polygon (pts (xy 11 11) (xy 23 11) (xy 23 34) (xy 11 34)))
  (filled_polygon (layer "B.Cu") (pts (xy 11 11) (xy 23 11) (xy 23 34) (xy 11 34))))
 (segment)pcb");
    std::ofstream(path, std::ios::binary) << pcb;
    doc.open(path);
    signal("distance_mm,z_ohm\n0,50\n5,68\n", "distance F.Cu 0 " + net + " 4 50 15 0");
    BenchReview session;
    session.load(csv, doc, editor, review);
    REQUIRE(session.result().findings.size() == 1);
    CHECK(session.result().findings.front().kind == Kind::ReturnGap);
    CHECK_FALSE(session.edit(0, review));
}
} // namespace
