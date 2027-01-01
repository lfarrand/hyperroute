// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_adaptive_tier_router.hpp"
#include "kr/ai_vlm_datasheet_digitizer.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <tuple>

namespace {
using namespace kr::ai_vlm;
using namespace kr::ai::adaptive;
using Kind = RegionKind;
using State = ConfirmationState;
constexpr OverlayBox full{1, 0, 0, 1'000'000, 1'000'000};

// Synthetic 600 dpi page and its separately supplied local worker transcription.
// Raster dimensions divide a million exactly, making every overlay testable.
struct Scan {
    std::vector<std::uint8_t> pixels = std::vector<std::uint8_t>(400 * 400, 255);
    Extraction result;
    Target target{};
    // A tiny bitmap alphabet for scanned table cells and ball labels.
    void label(unsigned x, unsigned y, std::string_view text, std::uint8_t ink) {
        static constexpr std::string_view alphabet = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ.-+%";
        static constexpr unsigned glyphs[] = {075557, 026227, 071747, 071717, 055711, 074717, 074757, 071111,
                                              075757, 075717, 025755, 065656, 034443, 065556, 074747, 074744,
                                              034553, 055755, 072227, 011152, 055655, 044447, 057755, 065555,
                                              025552, 065644, 025573, 065655, 034216, 072222, 055557, 055552,
                                              055775, 055255, 055222, 071247, 000002, 000700, 002720, 051245};
        static_assert(std::size(glyphs) == alphabet.size());
        for (char c : text) {
            if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
            auto i = alphabet.find(c);
            if (i != alphabet.npos) {
                for (unsigned bit = 0; bit < 15; ++bit)
                    if (glyphs[i] & (1u << (14 - bit))) pixels[(y + bit / 3) * 400 + x + bit % 3] = ink;
            }
            x += 4;
        }
    }

    Scan(Kind kind, std::initializer_list<std::vector<std::string>> rows) {
        target.kind = kind;
        target.symbol_pin_count = rows.size();
        int row = 0;
        for (const auto& strings : rows) {
            int col = 0;
            auto& ids = result.rows.emplace_back();
            for (const auto& text : strings) {
                unsigned x = 10 + col * 75, y = 10 + row * 48;
                unsigned w = 70, h = 42;
                if (kind == Kind::BallMap) {
                    x = 40 + (row % 2) * 150;
                    y = 40 + (row / 2) * 150;
                    w = h = 40;
                } else if (row >= 2 && kind == Kind::DcBias) {
                    x = 55 + (row - 2) * 100;
                    y = 140 + (row - 2) * 55;
                    w = h = 6;
                }
                for (unsigned ix = 0; ix < w; ++ix)
                    for (unsigned iy = 0; iy < h; ++iy) {
                        const int dx = int(ix) - 20, dy = int(iy) - 20;
                        const bool ink = kind == Kind::BallMap
                                             ? dx * dx + dy * dy <= 380
                                             : w == 6 || ix == 0 || iy == 0 || ix + 1 == w || iy + 1 == h;
                        if (ink) pixels[(y + iy) * 400 + x + ix] = 0;
                    }
                if (kind == Kind::BallMap)
                    label(x + 10, y + 10 + col * 10, text, 255);
                else if (w != 6)
                    label(x + 4, y + 18, text, 0);
                else if (row > 2) {
                    for (unsigned step = 0; step <= 100; ++step)
                        pixels[(y + 3 - 55 + step * 55 / 100) * 400 + x + 3 - 100 + step] = 0;
                }
                ids.push_back(result.cells.size());
                result.cells.push_back({{1, x * 2500, y * 2500, (x + w) * 2500, (y + h) * 2500}, text});
                ++col;
            }
            ++row;
        }
    }
    void merge_last(unsigned source) {
        auto& box = result.cells[source].box;
        const auto bottom = result.cells.back().box.bottom;
        for (unsigned y = box.bottom / 2500 - 1; y + 1 < bottom / 2500; ++y)
            for (unsigned x = box.left / 2500; x < box.right / 2500; ++x)
                pixels[y * 400 + x] = (x == box.left / 2500 || x + 1 == box.right / 2500) ? 0 : 255;
        box.bottom = bottom;
        result.rows.back().back() = source;
        result.cells.pop_back();
    }
    RasterPage page() const { return {kr::input_sha256("local PDF"), 1, 400, 400, 600, pixels}; }
    kr::ai_memory::DatasheetSpec sheet() const {
        kr::ai_memory::DatasheetSpec s;
        s.filename = "part.pdf";
        s.page_count = 2;
        s.pdf_sha256 = page().pdf_sha256;
        return s;
    }
    MtmdWorker worker() const {
        MtmdWorker w;
        w.capabilities.locality = "100% LOCAL · ZERO NETWORK";
        w.capabilities.event = kr::ai_worker_proto::Event::capabilities;
        w.capabilities.sandbox_enforced = w.capabilities.llamacpp = w.capabilities.mtmd = true;
        w.weights_loaded = w.projector_loaded = true;
        w.infer = [this](const PageCrop& c, Kind kind) {
            if (kind != target.kind || c.gray8 != pixels || c.box != full) throw std::runtime_error("crop");
            return result;
        };
        return w;
    }
    Digitization read() const { return digitize(page(), full, target, worker()); }
};

Scan pins() {
    return {Kind::Pinout, {{"1", "VDD"}, {"2", "GND"}, {"3", "IO"}}};
}
Scan limits() {
    return {Kind::AbsoluteMaximum, {{"Supply", "-100", "3300", "3600", "mV"}, {"IO", "0", "10", "20", "mV"}}};
}
Scan bias() {
    return {Kind::DcBias,
            {{"0", "10", "linear", "V"}, {"0", "110", "linear", "%"}, {"0", "100"}, {"5", "80"}, {"10", "60"}}};
}
void confirm(Digitization& d) {
    for (std::size_t i = 0; i < d.cells().size(); ++i)
        REQUIRE(d.review(i, State::UserConfirmed));
}

TEST_CASE("PDF region classification and outward rounding preserve exact raster provenance") {
    CHECK(detect_region("BGA pinout") == Kind::BallMap);
    CHECK(detect_region("Pin assignment") == Kind::Pinout);
    CHECK(detect_region("Absolute Maximum Ratings") == Kind::AbsoluteMaximum);
    CHECK(detect_region("MLCC DC-bias") == Kind::DcBias);
    CHECK(detect_region("Thermal derating") == Kind::ThermalDerating);
    CHECK(detect_region("Efficiency vs load") == Kind::Efficiency);
    CHECK_FALSE(detect_region("unrelated"));
    auto scan = pins();
    auto p = scan.page();
    OverlayBox selected{1, 24999, 25001, 27501, 30000};
    auto c = prepare_crop(p, selected);
    REQUIRE(c);
    CHECK(c->box == selected);
    CHECK(c->left == 9);
    CHECK(c->right == 12);
    CHECK(c->top == 10);
    CHECK(c->bottom == 12);
    CHECK(c->gray8 == std::vector<std::uint8_t>{255, 0, 0, 255, 0, 255});
    CHECK(c->crop_sha256 == kr::input_sha256(std::string("\xff\0\0\xff\0\xff", 6)));
    const auto digest = c->page_sha256;
    scan.pixels.back() = 42;
    CHECK(prepare_crop(p, selected)->page_sha256 != digest);
    CHECK(prepare_crop(p, selected)->crop_sha256 == c->crop_sha256);
    CHECK_FALSE(prepare_crop(p, {0, 1, 1, 2, 2}));
    CHECK_FALSE(prepare_crop(p, {1, 1, 1, 1, 2}));
    CHECK_FALSE(prepare_crop(p, {1, 0, 0, 1, 1000001}));
    p.dpi = 72;
    CHECK_FALSE(prepare_crop(p, full));
    p = scan.page();
    p.width++;
    CHECK_FALSE(prepare_crop(p, full));
    p.pdf_sha256 = "wrong";
    CHECK_FALSE(prepare_crop(p, full));
}

TEST_CASE("Unassessed means no values or inference without a verified local vision worker") {
    const auto s = pins();
    auto w = s.worker();
    unsigned calls = 0;
    w.infer = [&](const PageCrop&, Kind) -> Extraction {
        ++calls;
        throw std::runtime_error("failed");
    };
    auto check = [&](std::string_view reason, OverlayBox box = full) {
        auto d = digitize(s.page(), box, s.target, w);
        CHECK(d.status() == DigitizeStatus::Unassessed);
        CHECK(d.unassessed_reason() == reason);
        CHECK(d.cells().empty());
        CHECK_FALSE(d.interpolate(0));
        auto sheet = s.sheet();
        CHECK_FALSE(d.commit_to_datasheet_index(sheet));
        CHECK(sheet.pin_table.empty());
    };
    w.weights_loaded = false;
    check("mtmd_weights_absent");
    w.weights_loaded = true;
    w.projector_loaded = false;
    check("mtmd_weights_absent");
    w.projector_loaded = true;
    w.capabilities.locality.clear();
    check("offline_mtmd_unavailable");
    w.capabilities.locality = s.worker().capabilities.locality;
    w.capabilities.sandbox_enforced = false;
    check("offline_mtmd_unavailable");
    w.capabilities.sandbox_enforced = true;
    w.capabilities.mtmd = false;
    check("offline_mtmd_unavailable");
    w.capabilities.mtmd = true;
    check("invalid_page_region", {3, 0, 0, 10, 10});
    CHECK(calls == 0);
    check("mtmd_inference_failed");
    CHECK(calls == 1);
}

TEST_CASE("Review outlines follow shared ball decisions and reject a changed raster") {
    Scan scan{Kind::BallMap, {{"A1", "VDD"}, {"B1", "GND"}}};
    auto d = scan.read();
    auto color = [&] {
        const auto preview = d.render_review(scan.page());
        REQUIRE(preview.size() == 400 * 400 * 4);
        const auto corner = preview.begin() + 4 * (40 * 400 + 40);
        return std::vector<std::uint8_t>(corner, corner + 4);
    };
    CHECK(color() == std::vector<std::uint8_t>{242, 165, 0, 255});
    CHECK(d.review(0, State::UserConfirmed));
    CHECK(color() == std::vector<std::uint8_t>{242, 165, 0, 255});
    CHECK(d.review(1, State::UserConfirmed));
    CHECK(color() == std::vector<std::uint8_t>{0, 160, 94, 255});
    CHECK(d.review(1, State::UserEdited, "VCC"));
    CHECK(color() == std::vector<std::uint8_t>{32, 120, 255, 255});
    CHECK(d.review(0, State::Rejected));
    CHECK(color() == std::vector<std::uint8_t>{220, 42, 56, 255});
    scan.pixels[20] ^= 1;
    CHECK(d.render_review(scan.page()).empty());
    auto changed = scan.page();
    changed.pdf_sha256.clear();
    CHECK(d.render_review(changed).empty());
    scan.result.cells[0].box.right = 1'000'001;
    CHECK(scan.read().render_review(scan.page()).empty());
}

TEST_CASE("Merged pin assignments share review, with atomic PDF and confirmation gates") {
    auto s = pins();
    s.merge_last(3);
    auto d = s.read();
    REQUIRE(d.status() == DigitizeStatus::ReadyForReview);
    CHECK(d.warnings().empty());
    REQUIRE(d.cells().size() == 5);
    auto sheet = s.sheet();
    CHECK_FALSE(d.commit_to_datasheet_index(sheet));
    for (const auto& c : d.cells())
        CHECK(c.state == State::PendingReview);
    CHECK_FALSE(d.review(5, State::UserConfirmed));
    CHECK_FALSE(d.review(1, State::PendingReview));
    CHECK_FALSE(d.review(1, State::UserEdited, ""));
    CHECK_FALSE(d.review(1, State::UserConfirmed, "override"));
    const auto initial = d.audit_sha256();
    confirm(d);
    REQUIRE(d.review(3, State::Rejected));
    CHECK_FALSE(d.commit_to_datasheet_index(sheet));
    REQUIRE(d.review(3, State::UserEdited, "VSS"));
    CHECK(d.audit_sha256() != initial);
    CHECK(d.cells()[3].state == State::UserEdited);
    CHECK_FALSE(d.commit_to_datasheet_index(sheet));
    REQUIRE(d.review(3, State::UserConfirmed));
    sheet.page_count = 1;
    CHECK_FALSE(d.commit_to_datasheet_index(sheet));
    sheet.page_count = 2;
    sheet.pdf_sha256 = kr::input_sha256("new revision");
    CHECK_FALSE(d.commit_to_datasheet_index(sheet));
    CHECK(sheet.pin_table.empty());
    sheet = s.sheet();
    REQUIRE(d.commit_to_datasheet_index(sheet));
    REQUIRE(sheet.pin_table.size() == 3);
    CHECK(sheet.pin_table[2].text == "3 VSS");
    CHECK(sheet.pin_table[0].page == 2);
    auto crop = prepare_crop(s.page(), full);
    CHECK(sheet.pin_table[0].section.starts_with(
          "page=" + crop->page_sha256 + " crop=" + crop->crop_sha256 + " audit=" + d.audit_sha256() + " bbox=1/0/0/1000000/1000000"));
    REQUIRE(d.review(2, State::UserEdited, "1"));
    CHECK_FALSE(d.commit_to_datasheet_index(sheet));
    CHECK(sheet.pin_table.size() == 3);
}

TEST_CASE("Pin count, grid, overlay and malformed worker row refusals survive confirmation") {
    Scan s{Kind::BallMap, {{"A1", "VDD"}, {"A2", "GND"}, {"B1", "SDA"}, {"Z99", "SCL"}}};
    s.target.skipped_letters = "IOQSX";
    auto d = s.read();
    confirm(d);
    auto sheet = s.sheet();
    REQUIRE(d.commit_to_datasheet_index(sheet));
    CHECK(sheet.pin_table.back().text == "Z99 SCL");
    for (auto bad : {"A1", "I1", "O9", "Z100", "a1", "A0", "A01", "12", "A", "A-1"}) {
        s.result.cells[6].text = bad;
        auto refused = s.read();
        CHECK(refused.status() == DigitizeStatus::Refused);
        confirm(refused);
        CHECK_FALSE(refused.commit_to_datasheet_index(sheet));
    }
    s = pins();
    s.target.symbol_pin_count = 4;
    CHECK(s.read().error() == "pin_count");
    s.target.symbol_pin_count = 3;
    s.result.cells[0].text = "2";
    CHECK(s.read().error() == "invalid_or_duplicate_pin");
    s.result.cells[0].text = "1";
    s.result.cells[1].text = "IO";
    s.result.cells[3].text = "NC";
    auto warned = s.read();
    CHECK(warned.warnings().size() == 2);
    confirm(warned);
    CHECK(warned.commit_to_datasheet_index(sheet));
    CHECK(sheet.notes.size() == 2);
    s.result.cells[0].box.page_index = 2;
    CHECK(s.read().error() == "invalid_cells");
    s = pins();
    s.result.rows[0][0] = 98;
    CHECK(s.read().error() == "invalid_cells");
    s.result.rows.erase(s.result.rows.begin());
    CHECK(s.read().error() == "invalid_cells");
}

TEST_CASE("Merged absolute maximum cells normalize exact SI decimals and reject contradictory input") {
    auto s = limits();
    s.merge_last(4);
    s.target.expected_units["Supply"] = "V";
    s.result.cells[3].text = "+3600 mV";
    auto d = s.read();
    REQUIRE(d.status() == DigitizeStatus::ReadyForReview);
    auto sheet = s.sheet();
    REQUIRE_FALSE(d.commit_to_datasheet_index(sheet));
    confirm(d);
    REQUIRE(d.commit_to_datasheet_index(sheet));
    CHECK(sheet.abs_max_ratings.front().text == "Supply min=-0.1 typ=3.3 max=3.6 V");
    for (auto bad : {"3300 mA", "3.3 V", "nan", "1e999", "3..5", "1.", "-", ".", "0.0000001", "3601", "-101",
                     "100000000000000000000", "999999999999"}) {
        CHECK(d.review(2, State::UserEdited, bad));
        CHECK(d.error() == "rating_range");
        CHECK_FALSE(d.commit_to_datasheet_index(sheet));
    }
    CHECK(d.review(2, State::UserEdited, "0"));
    CHECK(d.review(4, State::UserEdited, "A"));
    CHECK(d.error() == "rating_unit");
    CHECK(d.review(4, State::UserEdited, "mV"));
    CHECK_FALSE(d.commit_to_datasheet_index(sheet));
    confirm(d);
    CHECK(d.commit_to_datasheet_index(sheet));
    s = limits();
    s.result.cells[5].text = "Supply";
    s.result.cells[9].text = "W";
    CHECK(s.read().error() == "rating_unit");
    for (auto symbol : {"V", "A", "mA", "W", "degC", "uF", "pF", "MHz"}) {
        Scan rating{Kind::AbsoluteMaximum, {{"Param", "0", "1.5", "2", symbol}}};
        auto item = rating.read();
        confirm(item);
        REQUIRE(item.commit_to_datasheet_index(sheet));
        const auto& fact = sheet.abs_max_ratings.back().text;
        if (std::string_view(symbol) == "pF")
            CHECK(fact == "Param min=0 typ=0.0000000000015 max=0.000000000002 F");
        if (std::string_view(symbol) == "MHz") CHECK(fact == "Param min=0 typ=1500000 max=2000000 Hz");
    }
    Scan contradictory{Kind::AbsoluteMaximum, {{"Input Voltage", "0", "1", "2", "A"}}};
    CHECK(contradictory.read().error() == "rating_unit");
    contradictory.result.cells[4].text = "bogus";
    CHECK(contradictory.read().error() == "rating_unit");
    Scan cold{Kind::AbsoluteMaximum, {{"T", "-274", "25", "85", "degC"}}};
    CHECK(cold.read().error() == "rating_range");
}

TEST_CASE("Curve controls stay inside physical axes and interpolate deterministically") {
    auto s = bias();
    auto incomplete = s;
    incomplete.result.rows.resize(3);
    incomplete.result.cells.resize(10);
    CHECK(incomplete.read().error() == "curve_axes");
    auto d = s.read();
    auto sheet = s.sheet();
    REQUIRE(d.status() == DigitizeStatus::ReadyForReview);
    CHECK(d.interpolate(0) == 100000);
    CHECK(d.interpolate(2500) == 90000);
    CHECK(d.interpolate(10000) == 60000);
    CHECK_FALSE(d.interpolate(-1));
    CHECK_FALSE(d.interpolate(10001));
    CHECK_FALSE(d.commit_to_datasheet_index(sheet));
    confirm(d);
    REQUIRE(d.commit_to_datasheet_index(sheet));
    CHECK(sheet.notes.back().text == "x=10 y=60");
    for (const auto& [i, bad] : std::vector<std::pair<int, std::string>>{{10, "0"},
                                                                         {10, "11"},
                                                                         {10, "-1"},
                                                                         {10, "4.0001"},
                                                                         {11, "101"},
                                                                         {11, "0"},
                                                                         {9, "105.1"},
                                                                         {2, "log"},
                                                                         {6, "broken"},
                                                                         {3, "A"},
                                                                         {7, "V"},
                                                                         {1, "1000001"},
                                                                         {0, "10"},
                                                                         {1, "9"}}) {
        auto invalid = d;
        REQUIRE(invalid.review(i, State::UserEdited, bad));
        CHECK(invalid.status() == DigitizeStatus::Refused);
        CHECK_FALSE(invalid.commit_to_datasheet_index(sheet));
        CHECK_FALSE(invalid.interpolate(0));
    }
    Scan thermal{Kind::ThermalDerating,
                 {{"-40", "125", "linear", "degC", "50"},
                  {"0", "5", "linear", "W"},
                  {"0", "2"},
                  {"50", "4"},
                  {"100", "1"}}};
    auto t = thermal.read();
    REQUIRE(t.interpolate(75000) == 2500);
    CHECK(t.review(10, State::UserEdited, "1"));
    CHECK(t.review(14, State::UserEdited, "4.1"));
    CHECK(t.error() == "curve_sample");
    CHECK(t.review(4, State::UserEdited, "150"));
    CHECK(t.error() == "curve_axes");
    Scan efficiency{
        Kind::Efficiency,
        {{"1", "100", "log", "mA"}, {"0", "100", "linear", "%"}, {"1", "80"}, {"10", "98"}, {"100", "90"}}};
    auto e = efficiency.read();
    CHECK(e.interpolate(5500) == 89000);
    CHECK(e.review(11, State::UserEdited, "101"));
    CHECK(e.status() == DigitizeStatus::Refused);
}

constexpr Bytes GiB = 1024 * MiB;
Memory profile(unsigned gib) {
    return {gib * GiB, gib * GiB, gib * GiB, 0, 2 * GiB, GiB, false};
}
Host local_host() {
    return {[] { return profile(128); },
            reference_peak,
            [](const Plan&, const CancelToken&) { return Feedback{950, 1, false}; },
            [] { return true; },
            [] { return true; },
            [] { return true; }};
}

TEST_CASE("Triage bounds prompt work and resolves mixed risks before tasks") {
    using namespace std::chrono;
    const std::vector<std::pair<std::string, Tier>> prompts{
        {"Hover U1", Tier::Lite},
        {"lookup R1", Tier::Lite},
        {"edit single-net CLK", Tier::Fast},
        {"Explain this clearance rule", Tier::Fast},
        {"Run SPICE", Tier::Pro},
        {"multi-sheet EMC/SPICE/thermal/ECO synthesis", Tier::MoE},
        {"digitize the datasheet", Tier::Pro},
        {"safety-critical mains/creepage check", Tier::MoE},
        {"hover high---VOLTAGE", Tier::MoE},
        {"domains remaining", Tier::Lite},
        {"BGA pinout", Tier::Pro},
        {"ECO synthesis", Tier::MoE},
        {std::string(8192, ' '), Tier::Fast},
        {std::string(8193, 'x'), Tier::MoE}};
    for (const auto& [prompt, tier] : prompts) {
        auto start = steady_clock::now();
        const auto score = classify(prompt);
        const auto elapsed = steady_clock::now() - start;
        CHECK(elapsed < milliseconds(20));
        CHECK(score.target == tier);
        CHECK(score.total == std::min(100u, score.task + score.scope + score.risk));
        CHECK_FALSE(score.rationale.empty());
        CHECK(score == classify(prompt));
    }
    CHECK(classify("hover", {1, 0, 0, true}).target == Tier::MoE);
    CHECK(classify("read page", {1, 0, 0, false, true}).target == Tier::Pro);
    CHECK(classify("edit", {1, 2}).target == Tier::Pro);
    CHECK(classify("EMC", {3}).target == Tier::MoE);
    CHECK(classify("thermal", {1, 0, 2}).target == Tier::MoE);
    CHECK(classify("safety ECO datasheet").rationale == "safety critical");
}

TEST_CASE("Headroom sweeps protect the renderer and never schedule an over-budget pack") {
    std::array<bool, 4> quant{};
    std::array<bool, 4> tier{};
    for (unsigned gib : {8, 16, 24, 64, 128}) {
        auto m = profile(gib);
        for (bool unified : {false, true}) {
            m.unified = unified;
            for (Bytes pressure = 0; pressure <= m.total; pressure += 256 * MiB) {
                m.available = m.total - pressure;
                auto plan = select_plan(Tier::MoE, m);
                auto lite = reference_peak(Tier::Lite, Quant::Q4_K_M, 4096);
                auto reserved = m.kicad + m.viewport + std::max(512 * MiB, m.available / 10);
                REQUIRE(bool(plan) == (lite + reserved <= m.available));
                if (!plan) continue;
                REQUIRE(plan->peak + reserved <= m.available);
                REQUIRE(plan->budget == m.available - reserved);
                REQUIRE(plan->peak == reference_peak(plan->tier, plan->quant, plan->context));
                CHECK(plan->context >= 4096);
                CHECK(plan->context <= 65536);
                quant[int(plan->quant)] = true;
                tier[int(plan->tier)] = true;
            }
        }
    }
    for (bool seen : quant)
        CHECK(seen);
    for (bool seen : tier)
        CHECK(seen);
    auto m = profile(24);
    m.working_set = 8 * GiB;
    m.allocated = 7 * GiB;
    CHECK_FALSE(select_plan(Tier::Lite, m));
    m.allocated = ~Bytes{0};
    CHECK_FALSE(select_plan(Tier::Lite, m));
    m = profile(128);
    m.viewport = ~Bytes{0};
    CHECK_FALSE(select_plan(Tier::Fast, m));
    CHECK_FALSE(select_plan(Tier::Fast, profile(8), 2048));
    CHECK_FALSE(select_plan(Tier::Fast, profile(8), 4096, {Tier::Pro}));
    CHECK_FALSE(select_plan(Tier::MoE, profile(128), 4096, {}, {}));
    CHECK_FALSE(select_plan(Tier::Fast, profile(128), 4096, {}, [](Tier, Quant, unsigned) { return 0; }));
    CHECK(reference_peak(Tier::Lite, Quant::Q4_K_M, 0) == 0);
    auto small = select_plan(Tier::MoE, profile(8), 4096);
    REQUIRE(small);
    CHECK(small->context == 4096);
    CHECK(small->speculative_k == 4);
    CHECK(small->slot == 0);
    CHECK(select_plan(Tier::MoE, profile(128))->quant == Quant::BF16);
}

TEST_CASE("Apple live memory includes the device ceiling and KiCad reserves") {
    auto m = probe_apple_memory(2 * GiB, GiB);
#if defined(__APPLE__) && defined(__aarch64__)
    REQUIRE(m.unified);
    REQUIRE(m.total > 0);
    REQUIRE(m.working_set > 0);
    CHECK(m.viewport == 2 * GiB);
    CHECK(m.kicad == GiB);
    const auto p = select_plan(Tier::MoE, m);
    const Bytes min_peak = reference_peak(Tier::Lite, Quant::Q4_K_M, 4096);
    const Bytes available = std::min(m.available, m.working_set > m.allocated ? m.working_set - m.allocated : 0);
    const Bytes reserved = m.viewport + m.kicad + std::max(512 * MiB, available / 10);
    CHECK(bool(p) == (min_peak + reserved <= available));
    CHECK((!p || p->peak + reserved <= available));
#else
    if (!m.total) CHECK_FALSE(select_plan(Tier::Lite, m));
#endif
}

TEST_CASE("Slot zero warm start escalates after unload and re-probes live pressure") {
    for (auto cause : {Stage::LowConfidence, Stage::MultiTool, Stage::Safety}) {
        GpuArbiter gpu;
        CancelToken cancel;
        ProgressQueue queue;
        auto host = local_host();
        unsigned probes = 0;
        std::vector<Tier> launches;
        host.probe = [&] {
            ++probes;
            return profile(128);
        };
        host.run = [&](const Plan& p, const CancelToken&) {
            launches.push_back(p.tier);
            if (cause == Stage::Safety) return Feedback{900, 3, true};
            if (cause == Stage::MultiTool) return Feedback{950, 2, false};
            return Feedback{699, 0, false};
        };
        CHECK(run_session(classify("hover"), host, gpu, cancel, queue) == Outcome::Verified);
        CHECK_FALSE(gpu.busy());
        CHECK(probes == launches.size());
        CHECK(launches.front() == Tier::Lite);
        CHECK(launches.back() == Tier::MoE);
        if (cause != Stage::Safety) CHECK(launches.at(1) == Tier::Pro);
        std::size_t count = 0;
        queue.drain([&](Progress e) {
            CHECK(e.tier == launches.at(count));
            CHECK(e.stage == (count ? cause : Stage::Started));
            ++count;
        });
        CHECK(count == launches.size());
        queue.drain([](Progress) { FAIL("duplicate event"); });
    }
    auto h = local_host();
    GpuArbiter gpu;
    CancelToken token;
    ProgressQueue q;
    int calls = 0;
    h.probe = [&] { return profile(calls ? 8 : 24); };
    h.run = [&](const Plan&, const CancelToken&) {
        ++calls;
        return Feedback{100, 1, false};
    };
    CHECK(run_session(classify("edit"), h, gpu, token, q) == Outcome::MemoryRefused);
    CHECK(calls == 1);
    CHECK_FALSE(gpu.busy());
    h.probe = [] { return profile(1); };
    CHECK(run_session(classify("lookup"), h, gpu, token, q) == Outcome::MemoryRefused);
    CHECK(calls == 1);
}

TEST_CASE("Manual tier pins cannot suppress independent CPU, KiCad or ngspice vetoes") {
    for (auto pin : {Tier::Lite, Tier::Fast, Tier::Pro, Tier::MoE}) {
        for (int failure = -1; failure < 3; ++failure) {
            auto h = local_host();
            unsigned calls = 0;
            std::vector<int> checks;
            h.run = [&](const Plan& p, const CancelToken&) {
                ++calls;
                CHECK(p.tier == pin);
                CHECK(p.cpu_required);
                CHECK(p.kicad_required);
                CHECK(p.ngspice_required);
                return Feedback{0, 4, true};
            };
            h.verify_cpu = [&] {
                checks.push_back(0);
                return failure != 0;
            };
            h.verify_kicad = [&] {
                checks.push_back(1);
                return failure != 1;
            };
            h.verify_ngspice = [&] {
                checks.push_back(2);
                return failure != 2;
            };
            GpuArbiter gpu;
            ProgressQueue q;
            auto result = run_session(classify("mains"), h, gpu, {}, q, {pin});
            CHECK(result == (failure < 0 ? Outcome::Verified : Outcome::VerificationFailed));
            CHECK(calls == 1);
            CHECK(checks == std::vector<int>{0, 1, 2});
        }
    }
}

TEST_CASE("Atomic UI cancellation and competing workers never leak GPU leases") {
    GpuArbiter gpu;
    CancelToken token;
    ProgressQueue queue, other;
    std::atomic<bool> running{false};
    auto host = local_host();
    host.run = [&](const Plan&, const CancelToken& stop) {
        running.store(true);
        running.notify_one();
        while (!stop.cancelled())
            std::this_thread::yield();
        return Feedback{};
    };
    Outcome result{};
    std::jthread session([&] { result = run_session(classify("hover"), host, gpu, token, queue); });
    running.wait(false);
    CHECK(gpu.busy());
    CHECK(run_session(classify("edit"), local_host(), gpu, {}, other) == Outcome::Busy);
    unsigned events = 0;
    queue.drain([&](Progress p) {
        CHECK(p.tier == Tier::Lite);
        ++events;
    });
    token.cancel();
    session.join();
    CHECK(events == 1);
    CHECK(result == Outcome::Cancelled);
    CHECK_FALSE(gpu.busy());
    CHECK(run_session(classify("edit"), host, gpu, token, other) == Outcome::Cancelled);
    CHECK(run_session(classify("edit"), local_host(), gpu, {}, other) == Outcome::Verified);
    host.run = [](const Plan&, const CancelToken&) -> Feedback { throw std::runtime_error("load failed"); };
    CHECK(run_session(classify("edit"), host, gpu, {}, other) == Outcome::WorkerFailed);
    CHECK_FALSE(gpu.busy());
    host.run = [](const Plan&, const CancelToken&) { return Feedback{1001, 0, false}; };
    CHECK(run_session(classify("edit"), host, gpu, {}, other) == Outcome::WorkerFailed);
    CancelToken during_probe;
    host.probe = [&] {
        during_probe.cancel();
        return profile(24);
    };
    CHECK(run_session(classify("edit"), host, gpu, during_probe, other) == Outcome::Cancelled);
    CHECK_FALSE(gpu.busy());
    host = local_host();
    CancelToken during_verify;
    host.verify_cpu = [&] {
        during_verify.cancel();
        return true;
    };
    CHECK(run_session(classify("edit"), host, gpu, during_verify, other) == Outcome::Cancelled);
}

TEST_CASE("One and many threads produce identical plans, overlays and audit hashes") {
    const auto scan = bias();
    auto once = [&] {
        auto d = scan.read();
        for (std::size_t i = 0; i < d.cells().size(); ++i)
            d.review(i, State::UserConfirmed);
        auto score = classify("synthesise EMC, SPICE and thermal results");
        auto plan = select_plan(score.target, profile(24));
        return std::tuple{score, plan, d.audit_sha256(), d.cells().back().box, d.interpolate(1234)};
    };
    auto expected = once();
    std::array<decltype(expected), 8> results{};
    std::vector<std::jthread> threads;
    for (auto& result : results)
        threads.emplace_back([&] { result = once(); });
    threads.clear();
    for (const auto& result : results)
        CHECK(result == expected);
}
} // namespace
