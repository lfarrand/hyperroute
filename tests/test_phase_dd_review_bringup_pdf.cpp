// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_bench_bringup_copilot.hpp"
#include "kr/ai_pdf_citation_thumbs.hpp"
#include "kr/gui_ai_design_review_board.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <array>
#include <cairo-pdf.h>
#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdlib>
#include <fontconfig/fontconfig.h>
#include <fstream>
#include <future>
#include <nlohmann/json.hpp>
#include <png.h>
#include <stdexcept>
#include <unistd.h>

namespace {
using kr::input_sha256;
using namespace kr::gui_ai;
using Json = nlohmann::json;

std::vector<ReviewCheckpoint> checks(ReviewDomain d, std::string_view board) {
    const int i = static_cast<int>(d);
    const bool broken = d == ReviewDomain::Power && !board.starts_with("fixed");
    const auto copper = d == ReviewDomain::Power ? board.substr(0, board.find('|')) : review_titles[i];
    return {{"rail",
             "DC solver",
             broken ? "drop > 50 mV" : "margin verified",
             {12 + i, -50, 16, "F.Cu", "/psu", "U1", 11, 15},
             input_sha256(copper),
             broken}};
}
TEST_CASE("955 staged fixes must prove clearance and support undo", "[955]") {
    DesignReviewBoard review("bad", checks);
    const auto before = review.release_dossier_json();
    REQUIRE_FALSE(review.accept("unknown"));
    REQUIRE_FALSE(review.accept("rail"));
    REQUIRE_FALSE(review.pass());
    REQUIRE_FALSE(review.undo());
    REQUIRE_FALSE(review.apply_ghost_fix("rail", {}));
    REQUIRE_FALSE(review.apply_ghost_fix("rail", [](auto&, auto&) {}));
    REQUIRE_FALSE(review.apply_ghost_fix("rail", [](auto& b, auto&) { b = "still bad"; }));
    REQUIRE_THROWS(review.apply_ghost_fix("rail", [](auto& b, auto&) {
        b = "fixed";
        throw std::runtime_error("edit failed");
    }));
    REQUIRE(review.release_dossier_json() == before);
    REQUIRE(review.apply_ghost_fix("rail", [](auto& b, auto&) { b = "fixed"; }));
    REQUIRE(review.board() == "fixed");
    REQUIRE_FALSE(review.checkpoints(ReviewDomain::Power).front().hard_error);
    REQUIRE_FALSE(review.apply_ghost_fix("rail", [](auto&, auto&) {}));
    REQUIRE(review.pass());
    REQUIRE(review.undo());
    REQUIRE(review.release_dossier_json() == before);
    REQUIRE_THROWS(DesignReviewBoard("bad", [](auto, auto) { return std::vector<ReviewCheckpoint>{}; }));
    REQUIRE_THROWS(DesignReviewBoard("bad", [](auto d, auto b) {
        auto list = checks(d, b);
        list.push_back(list.front());
        return list;
    }));
}

TEST_CASE("955 undo restores copper without reviving an invalidated signature", "[955]") {
    DesignReviewBoard review("bad", checks);
    auto sha = input_sha256("bad");
    REQUIRE(review.waive_with_reason("rail", "External supply isolated", sha, sha));
    REQUIRE(review.apply_ghost_fix("rail", [](auto& board, auto&) { board = "fixed"; }));
    REQUIRE(review.undo());
    CHECK(review.board() == "bad");
    CHECK_FALSE(review.pass());
    CHECK(Json::parse(review.hazard_explorer_json())["hazards"][0]["waiver_active"] == false);
}

TEST_CASE("955 six sequential domains, signed waivers and release parity", "[955]") {
    DesignReviewBoard review("bad|metadata", checks);
    const auto sha = input_sha256(review.board()), copper = input_sha256("bad");
    REQUIRE_FALSE(review.waive_with_reason("rail", " \t\n", sha, copper));
    REQUIRE_FALSE(review.waive_with_reason("rail", "bench evidence", copper, copper));
    REQUIRE_FALSE(review.waive_with_reason("rail", "bench evidence", sha, sha));
    REQUIRE_FALSE(review.pass());
    REQUIRE(review.waive_with_reason("rail", "Measured \"worst case\"\nwithin tolerance", sha, copper));
    for (int i = 0; i < 6; ++i) {
        REQUIRE(review.current() == static_cast<ReviewDomain>(i));
        if (i) {
            REQUIRE_FALSE(review.pass());
            REQUIRE(review.accept("rail"));
        }
        REQUIRE(review.pass());
    }
    REQUIRE_FALSE(review.current());
    REQUIRE_FALSE(review.pass());
    REQUIRE_FALSE(review.accept("rail"));
    const auto hazard = Json::parse(review.hazard_explorer_json());
    const auto dossier = Json::parse(review.release_dossier_json());
    REQUIRE(dossier.at("complete") == true);
    REQUIRE(dossier.at("hazards") == hazard.at("hazards"));
    REQUIRE(hazard.at("hazards").at(0) == dossier.at("domains").at(0).at("checkpoints").at(0));
    for (int i = 0; i < 6; ++i) {
        const auto& domain = dossier.at("domains").at(i);
        CHECK(domain.at("status") == "Passed");
        CHECK(domain.at("title") == review_titles[i]);
        const auto& row = domain.at("checkpoints").at(0);
        CHECK(row.at("xyz_nm") == Json::array({12 + i, -50, 16}));
        CHECK(row.at("schematic_nm") == Json::array({11, 15}));
        CHECK(row.at("proof") != "");
    }
    review.refresh("bad|metadata2");
    REQUIRE_FALSE(review.current());
    review.refresh("changed|metadata2");
    REQUIRE(review.current() == ReviewDomain::Power);
    REQUIRE_FALSE(review.pass());
    review.refresh("bad|metadata");
    REQUIRE_FALSE(review.pass());
    CHECK(Json::parse(review.hazard_explorer_json())["hazards"][0]["action"] == "Pending");
}

TEST_CASE("955 one and four worker proof orders produce identical manifests", "[955]") {
    auto run = [](int workers) {
        DesignReviewBoard review("fixed", [&](auto d, auto b) {
            std::vector<std::future<std::vector<ReviewCheckpoint>>> jobs;
            for (int w = 0; w < workers; ++w)
                jobs.push_back(std::async(std::launch::async, [=] {
                    std::vector<ReviewCheckpoint> result;
                    for (int i = w; i < 8; i += workers) {
                        auto row = checks(d, b).front();
                        row.id = std::to_string(i);
                        result.push_back(row);
                    }
                    return result;
                }));
            std::vector<ReviewCheckpoint> rows;
            for (auto& job : jobs) {
                auto part = job.get();
                rows.insert(rows.end(), part.begin(), part.end());
            }
            return rows;
        });
        while (auto domain = review.current()) {
            for (const auto& c : review.checkpoints(*domain))
                REQUIRE(review.accept(c.id));
            REQUIRE(review.pass());
        }
        return review.release_dossier_json();
    };
    REQUIRE(run(1) == run(4));
}

using namespace kr::ai_bench;
Circuit rail() {
    Circuit c;
    c.components = {{"V1", "vin", "0", Part::Supply, 5, {}, 0, 0.1},
                    {"U1", "vin", "rail", Part::Ldo, 0, LdoModel{"fb", 1.2, 10, 0.1, 0.3}, 40},
                    {"Rtop", "rail", "fb", Part::Resistor, 2000, {}, 100},
                    {"Rbot", "fb", "0", Part::Resistor, 1000},
                    {"Rload", "rail", "0", Part::Resistor, 100, {}, 10},
                    {"C_out", "rail", "0", Part::Capacitor, 1e-6},
                    {"D1", "0", "rail", Part::Diode, 1e-12}};
    c.candidates = {{Fault::ShortedCap, "C_out", 0.01},
                    {Fault::OpenFeedback, "Rtop"},
                    {Fault::ReversedDiode, "D1"},
                    {Fault::CurrentLimited, "U1", 0.01},
                    {Fault::ColdJoint, "Rload", 1000}};
    c.pads = {{"TP1", "rail", 100, 300, "F.Cu", Access::Top},
              {"TP2", "fb", 4321, -1234, "B.Cu", Access::Bottom},
              {"TP3", "vin", 99, 1100, "F.Cu", Access::Top},
              {"A0", "fb", 0, 0, "In1.Cu", Access::None}};
    c.ratings = {{Quantity::DcVolts, "rail", 4}, {Quantity::TemperatureC, "U1", 80}};
    return c;
}

TEST_CASE("956 live ngspice single faults agree with independent load-line solutions", "[956]") {
    // The upper feedback leg is open in case two. Otherwise the load
    // conductance includes the 3 kOhm divider. Diode leakage is negligible.
    constexpr double load = 1. / 100 + 1. / 3000;
    for (auto [fault, volts] : std::array{std::pair{Fault::ShortedCap, 0.3 / (100 + load)},
                                          std::pair{Fault::OpenFeedback, 5. / 1.001},
                                          std::pair{Fault::CurrentLimited, 0.01 / load}}) {
        auto c = rail();
        auto result = diagnose(c, {{Quantity::DcVolts, "TP1", volts, 0.01}});
        INFO(result.diagnostic);
        REQUIRE(result.status == Status::Ranked);
        REQUIRE(result.hypotheses.size() == 3);
        const auto& top = result.hypotheses.front();
        CHECK(top.injection.fault == fault);
        CHECK(std::abs(top.evidence.at(0).simulated - volts) < 1e-7);
        CHECK(top.normalized_rms < 1e-5);
        CHECK(top.exceeded_ratings.size() == (fault == Fault::OpenFeedback ? 1 : 0));
        CHECK(result.observed_overstress == top.exceeded_ratings);
        REQUIRE(result.next_probe);
        CHECK(static_cast<const Pad&>(*result.next_probe) == c.pads[1]);
        CHECK(std::abs(result.next_probe->information_bits - std::log2(3.)) < 1e-9);
        for (int i = 0; i < 3; ++i)
            CHECK(result.next_probe->expected_if_fault_v.at(i) == result.hypotheses[i].dc_volts.at("fb"));
    }
}

TEST_CASE("956 real meter, scope, temperature and fail-closed models", "[956]") {
    auto c = rail();
    std::vector<Reading> readings{{Quantity::ContinuityOhms, "rail", 0.01, 0.001},
                                  {Quantity::TemperatureC, "U1", 84.96, 1},
                                  {Quantity::TemperatureC, "Rload", 25, 1},
                                  {Quantity::ScopePeakVolts, "TP1", 0, 0.001, 1000}};
    auto result = diagnose(c, readings);
    INFO(result.diagnostic);
    REQUIRE(result.status == Status::Ranked);
    const auto& first = result.hypotheses.front();
    REQUIRE(first.injection.fault == Fault::ShortedCap);
    CHECK(first.evidence.size() == 4);
    CHECK(first.normalized_rms < 0.01);
    CHECK(result.observed_overstress == std::vector<std::string>{"U1"});
    c.pads.clear();
    auto open = diagnose(c, {{Quantity::ScopePeakVolts, "rail", 0.0999, 0.001, 1000}});
    REQUIRE(open.status == Status::Ranked);
    CHECK(open.hypotheses.front().injection.fault == Fault::OpenFeedback);
    CHECK_FALSE(open.next_probe);
    c.components[1].model.reset();
    auto absent = diagnose(c, readings);
    CHECK(absent.status == Status::Abstained);
    CHECK(absent.diagnostic == "missing_spice_model: U1");
    CHECK(absent.hypotheses.empty());
    auto invalid = rail();
    invalid.components[1].model->limit_a = 0;
    CHECK(diagnose(invalid, readings).status == Status::Abstained);
    invalid = rail();
    invalid.candidates = {{Fault::OpenFeedback, "Rload"}};
    CHECK(diagnose(invalid, readings).diagnostic == "invalid_open");
    CHECK_FALSE(absent.next_probe);
    c = rail();
    c.components.push_back({"U2", "rail", "0", Part::Subcircuit, 0});
    REQUIRE(diagnose(c, readings).diagnostic == "missing_spice_model: U2");
    c = rail();
    c.candidates[1].ref = "missing";
    REQUIRE(diagnose(c, readings).hypotheses.empty());
    REQUIRE(diagnose(rail(), {{Quantity::DcVolts, "no-such-pad", 0, 1}}).status == Status::Abstained);
}

namespace fs = std::filesystem;
using namespace kr::ai_pdf;
struct Folder {
    fs::path path;
    Folder() {
        auto name = (fs::temp_directory_path() / "citations-XXXXXX").string();
        REQUIRE(mkdtemp(name.data()));
        path = name;
    }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void make_pdf(const fs::path& file) {
    struct FontCleanup {
        ~FontCleanup() {
            cairo_debug_reset_static_data();
            FcFini();
        }
    };
    static FontCleanup cleanup;
    auto* surface = cairo_pdf_surface_create(file.c_str(), 300, 360);
    // Keep the link annotation outside compressed object streams.
    const cairo_pdf_version_t* versions = nullptr;
    int count = 0;
    cairo_pdf_get_versions(&versions, &count);
    if (count) cairo_pdf_surface_restrict_to_version(surface, versions[0]);
    auto* cr = cairo_create(surface);
    cairo_set_font_size(cr, 12);
    auto line = [&](int y, const std::string& text) {
        cairo_move_to(cr, 25, y);
        cairo_show_text(cr, text.c_str());
    };
    for (int i = 1; i <= 2; ++i) {
        const auto suffix = std::to_string(i);
        line(25, "Pinout U" + suffix);
        line(45, "Pin 1 VIN");
        line(70, "Table " + suffix + " Electrical Characteristics");
        for (int k = 0; k < 10; ++k)
            line(88 + k * 16, "Rail " + suffix + "-" + std::to_string(k) + "  3300 mV");
        cairo_set_source_rgb(cr, 0, 0, 1);
        cairo_rectangle(cr, 40, 250, 180, 44);
        cairo_fill(cr);
        cairo_set_source_rgb(cr, 0, 0, 0);
        line(315, "Figure " + suffix + " Layout");
        cairo_tag_begin(cr, CAIRO_TAG_LINK, "uri='https://example.invalid/never-open'");
        line(345, "External document");
        cairo_tag_end(cr, CAIRO_TAG_LINK);
        cairo_show_page(cr);
    }
    cairo_destroy(cr);
    cairo_surface_finish(surface);
    const auto status = cairo_surface_status(surface);
    cairo_surface_destroy(surface);
    REQUIRE(status == CAIRO_STATUS_SUCCESS);
}

void check_crop(const Library& library, const Anchor& a) {
    const auto crop = library.click(a);
    INFO(crop.diagnostic);
    REQUIRE(crop.diagnostic.empty());
    const auto b = a.bbox_pt;
    REQUIRE(crop.width == std::ceil(2 * b.right) - std::floor(2 * b.left));
    REQUIRE(crop.height == std::ceil(2 * b.bottom) - std::floor(2 * b.top));
    REQUIRE(crop.rgba.size() == std::size_t(crop.width * crop.height * 4));
    CHECK(crop.rgba.at(0) == 255);
    CHECK(crop.rgba.at(1) == 176);
    CHECK(crop.rgba.at(2) == 0);
    CHECK(crop.rgba.at(crop.rgba.size() - 3) == 176);
    CHECK(std::ranges::count(crop.rgba, 0) > 2 * crop.width + 2 * crop.height);
    png_image img{};
    img.version = PNG_IMAGE_VERSION;
    REQUIRE(png_image_begin_read_from_memory(&img, crop.png.data(), crop.png.size()));
    img.format = PNG_FORMAT_RGBA;
    std::vector<std::uint8_t> decoded(PNG_IMAGE_SIZE(img));
    REQUIRE(png_image_finish_read(&img, nullptr, decoded.data(), 0, nullptr));
    CHECK(decoded == crop.rgba);
    png_image_free(&img);
}

TEST_CASE("957 offline project index, twenty row chips and artwork", "[957]") {
    Folder dir;
    fs::create_directory(dir.path / "parts");
    auto file = dir.path / "parts" / "part.PDF";
    make_pdf(file);
    std::ifstream stream(file, std::ios::binary);
    std::string bytes{std::istreambuf_iterator<char>(stream), {}};
    REQUIRE(bytes.find("https://example.invalid/never-open") != std::string::npos);
    std::ofstream(dir.path / "broken.pdf") << "invalid";
    fs::create_symlink(file, dir.path / "link.pdf");
    Library library(dir.path);
    REQUIRE(library.rejected() == std::vector<fs::path>{"broken.pdf"});
    REQUIRE(library.anchors() == Library(dir.path).anchors());
    REQUIRE_FALSE(library.resolve(""));
    REQUIRE_FALSE(library.resolve("no data"));
    for (int i = 1; i <= 2; ++i) {
        const auto suffix = std::to_string(i);
        for (int k = 0; k < 10; ++k) {
            auto row = library.resolve("RAIL " + suffix + "-" + std::to_string(k), Kind::ElectricalRow);
            REQUIRE(row);
            CHECK(row->page_index == i - 1);
            CHECK(row->pdf_sha256 == input_sha256(bytes));
            CHECK(row->content_digest.size() == 64);
            CHECK(row->bbox_pt.left >= 24);
            CHECK(row->bbox_pt.top < 88 + k * 16);
            CHECK(row->bbox_pt.bottom > 88 + k * 16);
            check_crop(library, *row);
        }
        auto page = library.resolve("Page " + suffix, Kind::Page);
        auto table = library.resolve("Table " + suffix, Kind::Table);
        auto pin = library.resolve("Pinout U" + suffix, Kind::Pinout);
        auto fig = library.resolve("Figure " + suffix, Kind::LayoutFigure);
        REQUIRE(page);
        REQUIRE(table);
        REQUIRE(pin);
        REQUIRE(fig);
        CHECK(page->bbox_pt == Box{0, 0, 300, 360});
        CHECK(table->bbox_pt.bottom > 232);
        CHECK(pin->bbox_pt.bottom > 45);
        CHECK(fig->bbox_pt.top == 250);
        CHECK(fig->bbox_pt.right == 220);
        check_crop(library, *page);
        check_crop(library, *table);
        check_crop(library, *pin);
        auto crop = library.click(*fig);
        REQUIRE(crop.diagnostic.empty());
        const auto pixel = (20 * crop.width + 60) * 4;
        CHECK(crop.rgba.at(pixel) == 0);
        CHECK(crop.rgba.at(pixel + 2) == 255);
        CHECK(crop.png == library.click(*fig).png);
    }
}

TEST_CASE("956 and 957 concurrent workers match sequential simulations and crops", "[956][957]") {
    Folder dir;
    make_pdf(dir.path / "part.pdf");
    Library library(dir.path);
    auto chip = library.resolve("Figure 1", Kind::LayoutFigure);
    REQUIRE(chip);
    auto work = [&] {
        const auto d = diagnose(rail(), {{Quantity::DcVolts, "rail", 0.9677, 0.001}});
        auto crop = library.click(*chip);
        if (!crop.diagnostic.empty() || !d.next_probe) throw std::runtime_error("worker failed");
        return std::pair{d.next_probe->expected_if_fault_v, crop.png};
    };
    const auto serial = work();
    std::array<std::future<decltype(work())>, 4> jobs;
    for (auto& job : jobs)
        job = std::async(std::launch::async, work);
    for (auto& job : jobs)
        REQUIRE(job.get() == serial);
}

TEST_CASE("957 modified, forged and missing PDF chips fail closed", "[957]") {
    Folder dir;
    auto file = dir.path / "part.pdf";
    make_pdf(file);
    Library library(dir.path);
    auto chip = library.resolve("Rail 1-5", Kind::ElectricalRow);
    REQUIRE(chip);
    auto forged = *chip;
    forged.bbox_pt.right += 1;
    CHECK(library.click(forged).diagnostic == "stale_or_modified_pdf");
    std::ofstream(file, std::ios::app) << "\n% edited";
    const auto stale = library.click(*chip);
    CHECK(stale.diagnostic == "stale_or_modified_pdf");
    CHECK(stale.rgba.empty());
    fs::rename(file, dir.path / "moved.pdf");
    CHECK(library.click(*chip).diagnostic == "missing_pdf");
    fs::create_symlink(dir.path / "moved.pdf", file);
    CHECK(library.click(*chip).diagnostic == "missing_pdf");
}
} // namespace
