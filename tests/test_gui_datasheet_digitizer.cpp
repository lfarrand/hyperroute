// SPDX-License-Identifier: AGPL-3.0-or-later
#include "gui_datasheet_digitizer.hpp"
#include "gui_pdf_fixture.hpp"
#include "gui_runner.hpp"
#include "imgui_internal.h"
#include "kr/gui_schematic_editor.hpp"
#include "kr/input_sha256.hpp"
#include "test_environment.hpp"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <fstream>
#include <random>
#if defined(__APPLE__) && defined(__BLOCKS__)
#ifndef GL_SILENCE_DEPRECATION
#define GL_SILENCE_DEPRECATION
#endif
#include <GLFW/glfw3.h>
#endif

namespace {
using namespace kr;
using namespace ai_vlm;
using namespace ai_worker_proto;
using namespace gui_ai;
namespace fs = std::filesystem;

struct Lab {
    fs::path root = fs::temp_directory_path() / ("kr-vlm-" + std::to_string(std::random_device{}()));
    fs::path path = root / "part.pdf";
    std::atomic_bool cancel{false};
    std::string bytes;
    Lab() {
        REQUIRE(fs::create_directory(root));
        auto objects = tree({
            "q 112 0 0 56 16 44 cm /Scan Do Q",
            "BT /F1 10 Tf 10 125 Td (BGA ball map) Tj ET "
            "10 85 52 30 re 78 35 52 30 re S BT /F1 8 Tf 14 99 Td (A1 VIN) Tj 70 -50 Td (N14 GND) Tj ET",
            "BT /F1 8 Tf 5 130 Td (Absolute Maximum Ratings) Tj ET "
            "5 40 134 60 re 5 70 m 119 70 l 119 40 m 119 100 l S "
            "BT /F1 8 Tf 8 80 Td (VIN      0     3    5) Tj 0 -30 Td (IO        0     2    4) Tj 117 14 Td (V) Tj ET",
            "BT /F1 8 Tf 10 124 Td (MLCC DC bias) Tj 0 -14 Td (100 %) Tj 98 -94 Td (10 V) Tj ET "
            "18 105 m 18 24 l 128 24 l 18 100 m 73 80 l 128 57 l S"});
        objects[1].replace(objects[1].find("612 792"), 7, "144 144");
        objects[2].insert(objects[2].find("/Font"), "/XObject << /Scan 13 0 R >> ");
        objects.push_back(stream("FFFF B84F BAAF B84F FFFF 8C4F EAAF 8C4F >",
            "/Type /XObject /Subtype /Image /Width 16 /Height 8 /ColorSpace /DeviceGray "
            "/BitsPerComponent 1 /Filter /ASCIIHexDecode"));
        bytes = file_bytes(objects);
        std::ofstream(path, std::ios::binary) << bytes;
    }
    ~Lab() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    VisionPack model() const {
        VisionPack pack;
        const auto dir = krtest::environment("KR_DIGITIZER_TEST_PACK");
        REQUIRE(dir);
        pack.executable = gui_path(KR_NATIVE_WORKER);
        pack.scratch = root;
        pack.model.op = Operation::load_model;
        pack.model.pack_path = gui_path_text(gui_path(*dir) / "SmolVLM-256M-Instruct-Q8_0.gguf");
        pack.model.sha256 = "2a31195d3769c0b0fd0a4906201666108834848db768af11de1d2cef7cd35e65";
        pack.model.context_size = 8192;
        pack.projector.op = Operation::load_vision;
        pack.projector.mmproj_path = gui_path_text(gui_path(*dir) / "mmproj-SmolVLM-256M-Instruct-f16.gguf");
        pack.projector.expected_sha256 = "0802360aca1748f112ea510b8ff277c65b1361c8ef30ed89b83c9c7a60d08e96";
        return pack;
    }
};

#if defined(__APPLE__) && defined(__BLOCKS__)
TEST_CASE_METHOD(Lab, "A live local mtmd worker reads a PDF crop", "[.live-digitizer]") {
    auto bad = model();
    bad.projector.mmproj_path = gui_path_text(root / "missing.gguf");
    auto unavailable = bad.open(cancel);
    REQUIRE_FALSE(unavailable.send);
    CHECK(transcribe({}, {}, {}, unavailable, cancel).status() == DigitizeStatus::Unassessed);
    auto session = model().open(cancel);
    REQUIRE(session.send);
    const auto page = scan_page(path, 2, 300);
    bool sent = false, done = false;
    auto send = session.send;
    session.send = [&](const Request& r) {
        if (r.op == Operation::infer_vision) {
            CHECK(fs::is_regular_file(gui_path(r.image_path)));
            CHECK(r.board_sha256 == input_sha256(bytes));
            sent = true;
        }
        send(r);
    };
    std::string reply;
    auto read = session.read;
    session.read = [&](auto limit) {
        auto r = read(limit);
        if (r && r->event == Event::capabilities) {
            CHECK_FALSE(r->fixture);
            CHECK(r->mtmd);
            CHECK(r->sandbox_enforced);
        }
        if (r && r->event == Event::token) reply += r->token;
        if (r && r->event == Event::error) FAIL(r->error);
        if (r && r->event == Event::done) done = !r->cancelled;
        return r;
    };
    Target target{};
    target.kind = RegionKind::BallMap;
    target.symbol_pin_count = 2;
    target.symbol_pins = {"A1", "N14"};
    const auto result = transcribe(page, page.ink, target, session, cancel);
    CHECK(sent);
    CHECK(done);
    CHECK_FALSE(result.confirmed());
    CAPTURE(reply.substr(0, 256), result.unassessed_reason(), result.error());
    CHECK(result.cells().empty() == (result.status() == DigitizeStatus::Unassessed));
}
#endif

TEST_CASE_METHOD(Lab, "Missing local vision or model weights yield no values", "[digitizer]") {
    VisionPack missing;
    missing.scratch = root;
    missing.executable = gui_path(KR_NATIVE_WORKER);
    missing.model.op = Operation::load_model;
    missing.model.pack_path = gui_path_text(root / "missing.gguf");
    missing.model.sha256.assign(64, '0');
    auto session = missing.open(cancel);
    CHECK_FALSE(session.send);
    auto result = transcribe({}, {}, {}, session, cancel);
    CHECK(result.status() == DigitizeStatus::Unassessed);
    CHECK(result.cells().empty());
    CHECK_FALSE(result.interpolate(1));
    CHECK(is_projector("x/mmproj.gguf"));
    CHECK(is_projector("mmproj-256.gguf"));
    CHECK_FALSE(is_projector("vision.gguf"));
    Worker worker(gui_path(KR_NATIVE_WORKER), false);
    CHECK(worker.vision(missing.executable, root).executable.empty());
    if (worker.caps.llamacpp) {
        local_ai_manager::Manifest manifest;
        manifest.files = {{"mmproj.gguf", missing.model.sha256, 1}, {"model.gguf", missing.model.sha256, 1}};
        CHECK_THROWS(worker.load(root, manifest));
        manifest.files.push_back({"mmproj-other.gguf", missing.model.sha256, 1});
        CHECK_THROWS(worker.load(root, manifest));
        CHECK(worker.vision(missing.executable, root).executable.empty());
    }
}
} // namespace

#if defined(__APPLE__) && defined(__BLOCKS__)
namespace {
constexpr auto pins = R"([[["1",10,10,220,400,97],["VIN",250,10,960,400,92]],[["2",10,480,220,980,95],["GND",250,480,960,980,89]]])";
constexpr auto balls = R"([[["A1",0,0,450,460,92],["VIN",0,0,450,460,92]],[["N14",530,500,1000,1000,93],["GND",530,500,1000,1000,91]]])";
constexpr auto ratings = R"([
[["VIN",0,0,200,490,89],["0",200,0,400,490,90],["3",400,0,600,490,95],["5",600,0,800,490,97],["V",800,0,1000,1000,99]],
[["IO",0,510,200,1000,92],["0",200,510,400,1000,98],["2",400,510,600,1000,91],["4",600,510,800,1000,97],["V",800,0,1000,1000,96]]])";
constexpr auto curve = R"([
[["0",10,850,50,990,97],["10",900,850,940,990,95],["linear",50,850,940,990,97],["V",950,850,990,990,97]],
[["0",0,850,50,990,97],["100",0,0,120,140,95],["linear",0,140,60,950,97],["%",120,0,180,140,97]],
[["0",60,150,90,170,97],["100",60,150,90,170,93]],
[["5",490,430,510,450,97],["80",490,430,510,450,93]],
[["10",950,590,990,620,97],["50",950,590,990,620,93]]])";

struct Replay : Lab {
    std::string reply, png;
    bool vision = true;
    int position = 0;
    ai_memory::BoardSnapshot board{input_sha256("local board"), {{"U1", {"ABC", "", "BGA", "pins"}}}, {}};
    VisionStream session() {
        return {"scan", root, [&](const Request& r) {
            const auto parsed = decode_request(encode(r));
            position = 0;
            if (parsed.op == Operation::probe_capabilities) return;
            REQUIRE(parsed.op == Operation::infer_vision);
            CHECK(parsed.board_sha256 == input_sha256(bytes));
            CHECK(parsed.grammar.starts_with("root ::="));
            const auto path = gui_path(parsed.image_path);
            CHECK(path.parent_path().parent_path() == root);
            std::ifstream file(path, std::ios::binary);
            png.assign(std::istreambuf_iterator<char>(file), {});
            REQUIRE(png.starts_with("\x89PNG"));
            position = 1;
        }, [&](auto) -> std::optional<Response> {
            Response frame;
            frame.id = "scan";
            frame.event = Event::capabilities;
            frame.sandbox_enforced = frame.llamacpp = true;
            frame.mtmd = vision;
            frame.locality = "100% LOCAL \xc2\xb7 ZERO NETWORK";
            if (position == 1 || position == 2) {
                frame.event = Event::token;
                frame.token = position == 1 ? reply.substr(0, 7) : reply.substr(7);
            } else if (position) frame.event = Event::done;
            ++position;
            return frame;
        }};
    }
    Digitization read(const PdfScan& page, RegionKind kind, std::string text,
                      std::vector<std::string> ids = {}) {
        reply = std::move(text);
        Target t{};
        t.kind = kind;
        t.symbol_pin_count = ids.size();
        t.symbol_pins = std::move(ids);
        return transcribe(page, page.ink, t, session(), cancel);
    }
    static void approve(Digitization& d) {
        for (std::size_t i = 0; i < d.cells().size(); ++i) REQUIRE(d.review(i, ConfirmationState::UserConfirmed));
    }
};

TEST_CASE_METHOD(Replay, "PDF image, vector grid, merged cells and curve retain both DPI scales", "[digitizer]") {
    for (int dpi : {300, 600}) {
        std::string previous_png;
        int number = 0;
        for (const auto* text : {pins, balls, ratings, curve}) {
            const auto page = scan_page(path, ++number, dpi);
            CAPTURE(number, dpi);
            CHECK(page.width == unsigned(dpi * 2));
            CHECK(page.height == page.width);
            CHECK(page.page == unsigned(number - 1));
            CHECK(page.ink.left > 0);
            CHECK(page.ink.bottom < 1000000);
            const auto kind = RegionKind(number - 1);
            if (number > 1) CHECK(page.heading == kind);
            reply = "[" + std::to_string(number - 1) + ",1,2,998,999]";
            const auto detected = locate(page, session(), cancel);
            CHECK(detected.kind == kind);
            CHECK(detected.box.left == 1000);
            CHECK(detected.box.bottom == 999000);
            std::vector<std::string> ids;
            if (number == 1) ids = {"1", "2"};
            if (number == 2) ids = {"N14", "A1"};
            auto d = read(page, kind, text, ids);
            REQUIRE(d.status() == DigitizeStatus::ReadyForReview);
            CHECK(png != previous_png);
            previous_png = png;
            auto crop = prepare_crop(page.raster(), page.ink);
            REQUIRE(crop);
            CHECK(d.render_review(page.raster()).size() == crop->gray8.size() * 4);
            CHECK(d.cells()[0].box.page_index == page.page);
            if (number == 3) {
                CHECK(d.cells().size() == 9);
                CHECK(d.cells()[4].confidence == 96);
                CHECK(d.rows()[0][4] == d.rows()[1][4]);
            }
            if (number == 4) CHECK(d.interpolate(2500) == 90000);
            ai_memory::ProjectMemoryStore store(root);
            IndexEdit index;
            CHECK_FALSE(index.commit(root, store, board, "U1", page, d));
            if (number == 1 && dpi == 300) CHECK_FALSE(fs::exists(root / ".hyperroute-memory.json"));
            approve(d);
            REQUIRE(index.commit(root, store, board, "U1", page, d));
            ai_memory::ProjectMemoryStore reload(root);
            reload.reload();
            const auto sheet = reload.datasheet("pdf-" + page.sha256);
            REQUIRE(sheet);
            const auto& fact = number <= 2 ? sheet->pin_table.front() :
                               number == 3 ? sheet->abs_max_ratings.front() : sheet->notes.front();
            CHECK(fact.page == number);
            CHECK(fact.section.find("crop=" + crop->crop_sha256) != std::string::npos);
            CHECK(fact.section.find("bbox=" + std::to_string(page.page) + "/") != std::string::npos);
            CHECK(fact.section.find(" cell=") != std::string::npos);
            if (number == 2) CHECK(sheet->pin_table.back().text == "N14 GND");
            if (number == 3) CHECK(fact.text == "VIN min=0 typ=3 max=5 V");
            if (number == 4) CHECK(sheet->notes.back().text == "x=10 y=50");
            CHECK(index.undo(root, reload));
            CHECK_FALSE(index.undo(root, reload));
            CHECK_FALSE(reload.datasheet("pdf-" + page.sha256));
        }
    }
}

TEST_CASE_METHOD(Replay, "Edit invalidates approval and undo preserves the previous verified table", "[digitizer]") {
    auto scan = scan_page(path, 2, 300);
    fs::copy_file(path, root / (scan.sha256 + ".pdf"));
    ai_memory::ProjectMemoryStore memory(root);
    ai_memory::DatasheetSpec sheet;
    sheet.pdf_sha256 = scan.sha256;
    sheet.filename = scan.sha256 + ".pdf";
    sheet.page_count = 4;
    sheet.mpn = "ABC";
    sheet.package = "BGA";
    sheet.manufacturer = "Example";
    sheet.pin_table.push_back({"Verified", 1, "Page 1"});
    REQUIRE(memory.ingest("pdf-" + scan.sha256, sheet).empty());
    memory.save();
    const auto before = memory.json();
    auto review = read(scan, RegionKind::BallMap, balls, {"A1", "N14"});
    approve(review);
    IndexEdit index;
    CHECK(review.review(1, ConfirmationState::UserEdited, "VDD"));
    CHECK_FALSE(index.commit(root, memory, board, "U1", scan, review));
    CHECK(review.review(1, ConfirmationState::Rejected));
    CHECK_FALSE(index.commit(root, memory, board, "U1", scan, review));
    CHECK(memory.json() == before);
    CHECK(review.review(1, ConfirmationState::UserConfirmed));
    REQUIRE(index.commit(root, memory, board, "U1", scan, review));
    CHECK(memory.json().find("Verified") != std::string::npos);
    CHECK(memory.json().find("A1 VDD") != std::string::npos);
    auto unbound = board;
    unbound.parts.at("U1").verified = false;
    CHECK_FALSE(index.commit(root, memory, unbound, "U1", scan, review));
    auto changed = memory;
    changed.erase("pdf-" + scan.sha256);
    CHECK_FALSE(index.undo(root, changed));
    changed.save();
    CHECK_FALSE(index.undo(root, memory));
    memory.save();
    REQUIRE(index.undo(root, memory));
    memory.reload();
    CHECK(memory.json() == before);
    std::ofstream(path, std::ios::app) << "change";
    CHECK_FALSE(index.commit(root, memory, board, "U1", scan, review));
    CHECK(memory.json() == before);
}

TEST_CASE_METHOD(Replay, "Refuse malformed pages, missing vision, mismatched IDs and broken axes", "[digitizer]") {
    CHECK_THROWS(scan_page(path, 0, 300));
    CHECK_THROWS(scan_page(path, 5, 300));
    CHECK_THROWS(scan_page(path, 1, 72));
    CHECK_THROWS(scan_page("//host/share/remote.pdf", 1, 300));
    const auto page = scan_page(path, 2, 300);
    vision = false;
    auto d = read(page, RegionKind::BallMap, balls);
    CHECK(d.status() == DigitizeStatus::Unassessed);
    CHECK(d.cells().empty());
    CHECK(png.empty());
    CHECK_THROWS(locate(page, session(), cancel));
    vision = true;
    for (const auto& text : {"invalid json", "[[]]", "[[[1]]]", "[[[\"x\",1,2,3,4,101]]]",
                             "[[[\"x\",5,2,3,4,99]]]", "[[[\"x\",1,2,1001,4,90]]]"}) {
        CHECK(read(page, RegionKind::BallMap, text).cells().empty());
    }
    CHECK(read(page, RegionKind::BallMap, balls, {"A1"}).error() == "pin_count");
    CHECK(read(page, RegionKind::BallMap, balls, {"A1", "N13"}).error() == "symbol_pin_mismatch");
    CHECK(read(page, RegionKind::BallMap, balls, {"A1", "A1"}).error() == "symbol_pin_mismatch");
    auto duplicate = std::string(balls);
    duplicate.replace(duplicate.find("N14"), 3, "A1");
    CHECK(read(page, RegionKind::BallMap, duplicate, {"A1", "N14"}).error() == "invalid_or_duplicate_pin");
    auto wrong = std::string(ratings);
    wrong.replace(wrong.find("200,510"), 3, "110");
    CHECK(read(page, RegionKind::AbsoluteMaximum, wrong).error() == "rating_alignment");
    auto mismatch = std::string(ratings);
    mismatch[mismatch.rfind('V')] = 'A';
    CHECK(read(page, RegionKind::AbsoluteMaximum, mismatch).cells().empty());
    auto soa = read(page, RegionKind::DcBias, curve);
    CHECK(soa.review(11, ConfirmationState::UserEdited, "101"));
    CHECK(soa.error() == "curve_sample");
    CHECK(soa.review(11, ConfirmationState::UserEdited, "120"));
    CHECK_FALSE(soa.interpolate(2500));
    auto amps = std::string(curve);
    amps[amps.find('%')] = 'A';
    soa = read(page, RegionKind::SafeOperatingArea, amps);
    CHECK(soa.interpolate(2500) == 90000);
    Target limit{};
    limit.kind = RegionKind::SafeOperatingArea;
    limit.soa_limit_watts = 499;
    CHECK(transcribe(page, page.ink, limit, session(), cancel).error() == "curve_sample");
    limit.soa_limit_watts = 500;
    CHECK(transcribe(page, page.ink, limit, session(), cancel).status() == DigitizeStatus::ReadyForReview);
    CHECK(soa.review(3, ConfirmationState::UserEdited, "A"));
    CHECK(soa.error() == "curve_axes");
    CHECK(detect_region("Safe operating area") == RegionKind::SafeOperatingArea);
    auto broken = session();
    broken.read = [](auto) -> std::optional<Response> { throw std::runtime_error("Worker stopped."); };
    CHECK(transcribe(page, page.ink, limit, broken, cancel).cells().empty());
    cancel = true;
    CHECK(read(page, RegionKind::DcBias, curve).cells().empty());
}
} // namespace
#endif

#if defined(__APPLE__) && defined(__BLOCKS__)
namespace {
TEST_CASE_METHOD(Replay, "The overlay binds the open symbol and applies one explicit decision per field", "[digitizer]") {
    GuiSchematicEditor editor;
    editor.choose("Device:R");
    editor.click({50.8, 50.8});
    editor.save_as(root / "board.kicad_sch");
    editor.open(root / "board.kicad_sch");
    CHECK(sheet_target("R1", &editor, root / "other.kicad_pcb").pins.empty());
    const auto target = sheet_target("R1", &editor, root / "board.kicad_pcb");
    REQUIRE(target.pins == std::vector<std::string>{"1", "2"});
    board.parts["R1"] = board.parts.at("U1");
    auto* ctx = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {900, 2000};
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    DigitizerEditor view;
    ai_memory::ProjectMemoryStore memory(root);
    auto frame = [&](std::string button = {}, int cell = -1) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({500, 1900});
        ImGui::Begin("Digitizer");
        ImGui::SetNextItemOpen(true);
        if (!button.empty()) {
            if (cell >= 0) ImGui::PushID(cell);
            ctx->NavActivateDownId = ctx->NavActivateId = ImGui::GetID(button.c_str());
            if (cell >= 0) ImGui::PopID();
        }
        const auto changed = view.draw(root, memory, board, target, {});
        ImGui::End();
        ImGui::Render();
        return changed;
    };
    frame();
    auto part = board.parts.extract("R1");
    frame();
    board.parts.insert(std::move(part));
    std::promise<DigitizerEditor::Job> waiting;
    view.job = waiting.get_future();
    frame("Cancel PDF analysis");
    CHECK(view.cancel);
    waiting.set_value(Region{});
    view.poll();
    view.open(path, target);
    view.job.wait();
    frame();
    REQUIRE(view.page);
    CHECK(view.binding == target);
    view.accept(Region{RegionKind::Pinout, view.page->ink});
    view.accept(read(*view.page, RegionKind::Pinout, pins, target.pins));
    REQUIRE(view.review.cells().size() == 4);
    CHECK_FALSE(frame("Commit confirmed region"));
    // The headless draw list uses a test texture ID. It does not access OpenGL.
    view.texture = 1;
    view.upload = false;
    frame("Reject", 1);
    CHECK(view.review.cells()[1].state == ConfirmationState::Rejected);
    for (int i = 0; i < 4; ++i) frame("Confirm", i);
    REQUIRE(view.review.confirmed());
    const auto original = memory.json();
    CHECK(frame("Commit confirmed region"));
    CHECK(memory.json() != original);
    CHECK(frame("Undo datasheet commit"));
    CHECK(memory.json() == original);
    view.texture = 0;
    view.accept(read(*view.page, RegionKind::Pinout, pins, target.pins));
    frame("Change crop and clear decisions");
    CHECK(view.review.cells().empty());
    frame("Read crop");
    REQUIRE(view.job.valid());
    view.job.wait();
    frame();
    CHECK(view.notice.starts_with("unassessed"));
    frame("Find region");
    REQUIRE(view.job.valid());
    view.job.wait();
    frame();
    CHECK(view.notice.starts_with("unassessed"));
    view.double_dpi = true;
    frame("Render selected page");
    REQUIRE(view.job.valid());
    view.job.wait();
    frame();
    REQUIRE(view.page);
    CHECK(view.page->dpi == 600);
    view.binding.pins.clear();
    view.start({}, false);
    CHECK_FALSE(view.job.valid());
    view.job = std::async(std::launch::async, []() -> DigitizerEditor::Job { return Region{}; });
    view.job.wait();
    view.cancel = true;
    view.poll();
    CHECK(view.notice.find("cancelled") != std::string::npos);
    ImGui::DestroyContext(ctx);
}

TEST_CASE_METHOD(Replay, "One and four threads replay the same PDF row and audit digest three times", "[digitizer]") {
    const auto run = [&]() {
        const auto page = scan_page(path, 1, 300);
        const auto scratch = root / std::to_string(std::random_device{}());
        if (!fs::create_directory(scratch)) throw std::runtime_error("Cannot open test directory.");
        int event = 0;
        VisionStream channel{"scan", scratch, [&](const Request& r) {
            event = r.op == Operation::probe_capabilities ? 0 : 1;
        }, [&](auto) -> std::optional<Response> {
            Response r;
            r.id = "scan";
            r.event = event == 0 ? Event::capabilities : event == 1 ? Event::token : Event::done;
            r.locality = "100% LOCAL \xc2\xb7 ZERO NETWORK";
            r.sandbox_enforced = r.llamacpp = r.mtmd = true;
            r.token = pins;
            ++event;
            return r;
        }};
        Target t{};
        t.kind = RegionKind::Pinout;
        t.symbol_pins = {"1", "2"};
        t.symbol_pin_count = 2;
        const auto d = transcribe(page, page.ink, t, channel, cancel);
        return d.audit_sha256();
    };
    const auto expected = run();
    REQUIRE(expected.size() == 64);
    for (int round = 0; round < 3; ++round) {
        CHECK(run() == expected);
        std::vector<std::future<std::string>> tasks;
        for (int i = 0; i < 4; ++i) tasks.push_back(std::async(std::launch::async, run));
        for (auto& task : tasks) CHECK(task.get() == expected);
    }
}
} // namespace
#endif

#if defined(__APPLE__) && defined(__BLOCKS__)
namespace {
TEST_CASE_METHOD(Lab, "A native OpenGL preview maps a drag to the displayed page", "[.live-digitizer]") {
    REQUIRE(glfwInit());
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    auto* window = glfwCreateWindow(640, 900, "Digitizer test", nullptr, nullptr);
    REQUIRE(window);
    glfwMakeContextCurrent(window);
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.DisplaySize = {640, 900};
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    io.BackendRendererUserData = window;
    {
        DigitizerEditor view;
        view.binding = {"U1", {"1", "2"}};
        view.accept(scan_page(path, 1, 300));
        ai_memory::ProjectMemoryStore memory(root);
        ai_memory::BoardSnapshot board{input_sha256("board"), {{"U1", {"ABC", "", "BGA", "pin"}}}, {}};
        const auto frame = [&]() {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos({0, 0});
            ImGui::SetNextWindowSize({500, 890});
            ImGui::Begin("PDF");
            ImGui::SetNextItemOpen(true);
            view.draw(root, memory, board, view.binding, {});
            ImGui::End();
            ImGui::Render();
        };
        frame();
        CHECK_FALSE(view.upload);
        CHECK(glIsTexture(view.texture));
        io.AddMousePosEvent(60, 320);
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMousePosEvent(360, 490);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        CHECK(view.region.box != view.page->ink);
        CHECK(view.region.box.right > view.region.box.left);
    }
    io.BackendRendererUserData = nullptr;
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();
}
} // namespace
#endif
