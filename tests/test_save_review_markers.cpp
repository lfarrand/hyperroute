// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/save_review_markers.hpp"

#include "kr/gerber_reader.hpp"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <fstream>

namespace {
namespace fs = std::filesystem;
using namespace kr;

void write_file(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    REQUIRE(out.good());
}

struct Design {
    fs::path dir = fs::temp_directory_path() /
        ("kr-save-review-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path board = dir / "main.kicad_pcb";
    fs::path project = dir / "main.kicad_pro";
    fs::path rules = dir / "main.kicad_dru";
    fs::path root = dir / "main.kicad_sch";
    fs::path child = dir / "blocks" / "amp.kicad_sch";
    fs::path leaf = dir / "blocks" / "filter.kicad_sch";
    fs::path plot = dir / "top.gbr";
    fs::path audit = dir / "audit.json";
    ReviewSources files{board, {}, {}, false};
    ReviewMarker pad{ReviewView::board, board, "pad-uuid", {}, "Check the pad."};
    ReviewMarker pin{ReviewView::sheet, leaf, "symbol-uuid:2", "/abc/22/33", "Check pin 2."};
    ReviewMarker layer{ReviewView::fabrication, plot, "L1:draw-15", {}, "Check the gap."};
    SaveReviewMarkers review{{{"local", ReviewCost::local}, {"audit", ReviewCost::on_request}}};

    Design() {
        REQUIRE(fs::create_directories(child.parent_path()));
        write_file(board, "(kicad_pcb)");
        write_file(project, "{}");
        write_file(rules, "(version 1)");
        write_file(root, R"((kicad_sch (uuid ABC)
            (sheet (uuid 11) (property "Sheetfile" "blocks/amp.kicad_sch"))
            (sheet (uuid 22) (property "Sheetfile" "blocks/amp.kicad_sch"))))");
        write_file(child, R"((kicad_sch (uuid def)
            (sheet (uuid 33) (property "Sheetfile" "filter.kicad_sch"))))");
        write_file(leaf, "(kicad_sch (uuid 44))");
        write_file(plot, "M02*");
        write_file(audit, "{}");
        files.link(GerberView{"", {plot, audit}, false});
    }

    ~Design() {
        std::error_code error;
        fs::remove_all(dir, error);
        if (error) WARN(error.message());
    }

    const ReviewResult& local() const { return review.results().at("local"); }

    void publish() {
        review.saved(files);
        auto job = review.take_job();
        REQUIRE(job);
        REQUIRE(review.finish(job, {{"local", {ReviewState::failed, {pin, pad, layer}, "Three faults."}}}));
    }
};

const ReviewOutcome pass{ReviewState::passed, {}, {}};

TEST_CASE_METHOD(Design, "Save review combines two saves during a check and rejects the old pass", "[save-review]") {
    REQUIRE_FALSE(review.take_job());
    REQUIRE_FALSE(review.request("audit"));
    REQUIRE_FALSE(review.finish({}, {}));
    publish();
    const auto first = review.revision();
    review.saved(files);
    REQUIRE(local().outcome.state == ReviewState::stale);
    REQUIRE(local().revision == first);
    REQUIRE(local().outcome.markers.size() == 3);
    auto old = review.take_job();
    REQUIRE(old);
    REQUIRE(review.request("local"));
    REQUIRE(review.request("audit"));
    write_file(board, "edit 1");
    review.saved(files);
    write_file(board, "edit 2");
    review.saved(files);
    REQUIRE_FALSE(review.take_job());
    REQUIRE_FALSE(review.finish(old, {{"local", pass}}));
    REQUIRE(local().outcome.state == ReviewState::stale);
    auto latest = review.take_job();
    REQUIRE(latest);
    REQUIRE(latest->revision == first + 3);
    REQUIRE(latest->scopes == std::set<std::string>{"local"});
    REQUIRE(latest->inputs.bytes.at(board) == "edit 2");
    REQUIRE(old->inputs.bytes.at(board) == "(kicad_pcb)");
    REQUIRE_FALSE(review.finish(old, {{"local", pass}}));
    REQUIRE(review.finish(latest, {{"local", {ReviewState::failed, {pad}, "Pad fault."}}}));
    REQUIRE_FALSE(review.finish(old, {{"local", pass}}));
    REQUIRE_FALSE(review.finish(latest, {{"local", pass}}));
    REQUIRE(local().revision == latest->revision);
    REQUIRE(local().digest == latest->inputs.digest);
    REQUIRE(local().outcome.state == ReviewState::failed);
    REQUIRE(local().outcome.markers == std::vector<ReviewMarker>{pad});
    REQUIRE_FALSE(review.take_job());
}

TEST_CASE_METHOD(Design, "Save review detects a change to one input without a board edit", "[save-review]") {
    publish();
    const auto previous = local().digest;
    SECTION("Only the child sheet changes") { write_file(child, "(kicad_sch (uuid def))"); }
    SECTION("Only the nested sheet changes") { write_file(leaf, "(kicad_sch (uuid 45))"); }
    SECTION("Only the project changes") { write_file(project, "{\"name\":\"amp\"}"); }
    SECTION("Only the rule file changes") { write_file(rules, "(version 2)"); }
    SECTION("A rule file disappears") { REQUIRE(fs::remove(rules)); }
    SECTION("The netlist appears") { write_file(dir / "main.net", "net"); }
    SECTION("Only the plot changes") { write_file(plot, std::string("M0\0*", 4)); }
    SECTION("Only the audit changes") { write_file(audit, "[]"); }
    review.changed();
    REQUIRE(local().outcome.state == ReviewState::stale);
    REQUIRE(local().digest == previous);
    REQUIRE(review.select("local", local().revision, pad).state == ReviewSelection::stale);
    auto next = review.take_job();
    REQUIRE(next);
    REQUIRE(next->inputs.digest.size() == 64);
    REQUIRE(next->inputs.digest != previous);
    REQUIRE(next->inputs.problem.empty());
    REQUIRE(review.finish(next, {{"local", pass}}));
    REQUIRE(local().outcome.state == ReviewState::passed);
    REQUIRE(local().outcome.markers.empty());
}

TEST_CASE_METHOD(Design, "Save review keeps the state and revision of each scope", "[save-review]") {
    SaveReviewMarkers checks({{"rules", ReviewCost::local}, {"nets", ReviewCost::local},
                              {"pins", ReviewCost::local}, {"layout", ReviewCost::local},
                              {"absent", ReviewCost::local}, {"fab", ReviewCost::on_request}});
    checks.saved(files);
    REQUIRE_FALSE(checks.request("unknown"));
    auto fast = checks.take_job();
    REQUIRE(fast);
    REQUIRE_FALSE(fast->scopes.contains("fab"));
    REQUIRE(checks.finish(fast, {{"rules", pass}, {"nets", {ReviewState::skipped, {}, "No netlist."}},
                                 {"pins", {ReviewState::incomplete, {}, "No pin data."}},
                                 {"layout", {ReviewState::failed, {pad}, {}}}, {"fab", pass}}));
    const auto& rows = checks.results();
    REQUIRE(rows.at("rules").outcome.state == ReviewState::passed);
    REQUIRE(rows.at("nets").outcome.state == ReviewState::skipped);
    REQUIRE(rows.at("pins").outcome.state == ReviewState::incomplete);
    REQUIRE(rows.at("layout").outcome.state == ReviewState::failed);
    REQUIRE(rows.at("absent").outcome.state == ReviewState::not_run);
    REQUIRE(rows.at("fab").outcome.state == ReviewState::not_run);
    REQUIRE_FALSE(checks.take_job());
    REQUIRE(checks.request("fab"));
    auto slow = checks.take_job();
    REQUIRE(slow);
    REQUIRE(slow->scopes == std::set<std::string>{"fab"});
    REQUIRE_FALSE(checks.finish(fast, {{"layout", pass}}));
    REQUIRE(checks.finish(slow, {{"fab", {ReviewState::failed, {layer}, {}}}, {"layout", pass}}));
    REQUIRE(rows.at("layout").outcome.state == ReviewState::failed);
    REQUIRE(rows.at("fab").outcome.state == ReviewState::failed);
    checks.saved(files);
    REQUIRE(rows.at("fab").outcome.state == ReviewState::stale);
    REQUIRE(rows.at("fab").revision == slow->revision);
    REQUIRE(rows.at("absent").outcome.state == ReviewState::not_run);
    REQUIRE(rows.at("absent").digest.empty());
    auto repeat = checks.take_job();
    REQUIRE(repeat);
    REQUIRE(repeat->inputs.digest == fast->inputs.digest);
    REQUIRE(checks.finish(repeat, {}));
    REQUIRE(rows.at("rules").outcome.state == ReviewState::not_run);
    REQUIRE(rows.at("fab").outcome.state == ReviewState::stale);
}

TEST_CASE_METHOD(Design, "Save review selects the exact instance, board object and fabrication view", "[save-review]") {
    publish();
    const auto revision = review.revision();
    for (const auto& marker : local().outcome.markers) {
        const auto link = review.select("local", revision, marker);
        REQUIRE(link.state == ReviewSelection::ready);
        REQUIRE(link.target == marker);
        REQUIRE(link.explanation.empty());
    }
    REQUIRE(review.select("audit", revision, layer).state == ReviewSelection::stale);
    REQUIRE(review.select("local", revision + 1, pad).state == ReviewSelection::stale);
    REQUIRE(fs::remove(plot));
    auto missing = review.select("local", revision, layer);
    REQUIRE(missing.state == ReviewSelection::missing_target);
    REQUIRE_FALSE(missing.target);
    REQUIRE(missing.explanation.find("top.gbr") != std::string::npos);
    REQUIRE(local().outcome.state == ReviewState::stale);
    REQUIRE(review.select("local", revision, layer).state == ReviewSelection::missing_target);
    REQUIRE(review.select("local", revision, pin).state == ReviewSelection::stale);
}

TEST_CASE_METHOD(Design, "Save review refuses a marker with an invalid target", "[save-review]") {
    SECTION("Another instance") { pin.instance = "/abc/99/33"; }
    SECTION("Another file") { pin.file = root; }
    SECTION("No object") { pin.object.clear(); }
    SECTION("A sheet path on a board marker") { pad.instance = pin.instance; pin = pad; }
    SECTION("An unrelated fabrication file") { layer.file = project; pin = layer; }
    publish();
    auto link = review.select("local", review.revision(), pin);
    REQUIRE(link.state == ReviewSelection::missing_target);
    REQUIRE_FALSE(link.target);
    REQUIRE_FALSE(link.explanation.empty());
}

TEST_CASE_METHOD(Design, "Save review detects changes before a file event arrives", "[save-review]") {
    publish();
    REQUIRE(review.request("audit"));
    SECTION("The change occurs during a check") {
        auto ticket = review.take_job();
        REQUIRE(ticket);
        write_file(rules, "(version 2)");
        REQUIRE_FALSE(review.finish(ticket, {{"audit", pass}}));
    }
    SECTION("The change occurs before the check starts") { write_file(project, "[]"); }
    auto fresh = review.take_job();
    REQUIRE(fresh);
    REQUIRE(fresh->scopes == std::set<std::string>{"local"});
    REQUIRE(local().outcome.state == ReviewState::stale);
    REQUIRE(review.results().at("audit").outcome.state == ReviewState::not_run);
}

TEST_CASE_METHOD(Design, "Save review cannot pass with incomplete inputs", "[save-review]") {
    SECTION("Missing sheet") { REQUIRE(fs::remove(leaf)); }
    SECTION("Missing board") { REQUIRE(fs::remove(board)); }
    SECTION("Missing plot") { REQUIRE(fs::remove(plot)); }
    SECTION("Partial Gerber view") { files.link(GerberView{"", {plot}, true}); }
    SECTION("Malformed sheet") { write_file(child, "("); }
    SECTION("Invalid file type") { files.schematic = board; }
    SECTION("Missing identity") { write_file(root, "(kicad_sch)"); }
    SECTION("Missing sheet name") { write_file(root, "(kicad_sch (uuid abc) (sheet (uuid 11)))"); }
    SECTION("Recursive sheet") {
        write_file(child, R"((kicad_sch (uuid def) (sheet (uuid 33) (property "Sheetfile" "amp.kicad_sch"))))");
    }
    review.saved(files);
    auto ticket = review.take_job();
    REQUIRE(ticket);
    REQUIRE_FALSE(ticket->inputs.problem.empty());
    REQUIRE(review.finish(ticket, {{"local", pass}}));
    REQUIRE(local().outcome.state == ReviewState::incomplete);
    REQUIRE(local().outcome.detail == ticket->inputs.problem);
}

TEST_CASE_METHOD(Design, "Save review distinguishes an optional sheet from a required sheet", "[save-review]") {
    REQUIRE(fs::remove(root));
    review.saved(files);
    auto board_only = review.take_job();
    REQUIRE(board_only);
    REQUIRE(board_only->inputs.problem.empty());
    REQUIRE(review.finish(board_only, {{"local", pass}}));
    files.schematic = root;
    review.saved(files);
    auto required = review.take_job();
    REQUIRE(required);
    REQUIRE_FALSE(required->inputs.problem.empty());
    REQUIRE(required->inputs.digest != board_only->inputs.digest);
}
TEST_CASE_METHOD(Design, "Save review uses the netlist of the selected schematic", "[save-review]") {
    files.schematic = dir / "separate.kicad_sch";
    fs::rename(root, files.schematic);
    publish();
    write_file(dir / "separate.net", "new net");
    review.changed();
    auto next = review.take_job();
    REQUIRE(next);
    REQUIRE(next->inputs.digest != local().digest);
    REQUIRE(next->inputs.sheets.at("/abc/11/33") == leaf);
    REQUIRE(next->inputs.sheets.at("/abc/22/33") == leaf);
}

TEST_CASE_METHOD(Design, "Save review cancels a pending request if the input changes", "[save-review]") {
    SaveReviewMarkers checks({{"fab", ReviewCost::on_request}});
    checks.saved(files);
    REQUIRE_FALSE(checks.take_job());
    REQUIRE(checks.request("fab"));
    auto first = checks.take_job();
    REQUIRE(first);
    REQUIRE(checks.finish(first, {{"fab", pass}}));
    REQUIRE(checks.request("fab"));
    write_file(plot, "new plot");
    REQUIRE_FALSE(checks.take_job());
    REQUIRE(checks.results().at("fab").outcome.state == ReviewState::stale);
}
}  // namespace
