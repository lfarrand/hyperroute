// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_datasheet_rag_bboxes.hpp"
#include "kr/ai_bom_datasheet_indexer.hpp"
#include "kr/input_sha256.hpp"
#include "gui_pdf_fixture.hpp"
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <future>
#include <random>
#include <stdexcept>
#include <limits>

namespace {
namespace fs = std::filesystem;
using namespace kr::datasheet_rag;
using kr::pdf_datasheet::Box;
using kr::pdf_datasheet::extract;

struct Folder {
    fs::path root =
        fs::canonical(fs::temp_directory_path()) / ("hr-rag-" + std::to_string(std::random_device{}()));
    fs::path project = root / "project", drop = root / "dropped", cache = root / "private";
    Sources sources{drop, project, cache};
    Folder() {
        REQUIRE(fs::create_directory(root));
        fs::create_directories(project / "datasheets" / "nested");
        fs::create_directories(drop / "parts");
        fs::create_directory(cache);
    }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

void write_bytes(const fs::path& p, const std::string& bytes) {
    REQUIRE(std::ofstream(p, std::ios::binary) << bytes);
}

std::string be(unsigned value, int n) {
    std::string data;
    while (n--) data += static_cast<char>((value >> (8 * n)) & 255);
    return data;
}

// Stored DEFLATE block in a zlib stream, including Adler-32.
std::string packed(const std::string& bytes) {
    REQUIRE(bytes.size() < 65536);
    const auto n = static_cast<unsigned>(bytes.size());
    auto header = be(n ^ 65535, 2) + be(n, 2);
    std::reverse(header.begin(), header.end());
    unsigned a = 1, b = 0;
    for (unsigned char c : bytes) {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    return stream("\x78\x01\x01"s + header + bytes + be(b * 65536 + a, 4), "/Filter /FlateDecode");
}

// Both page dictionaries and the page tree live in one compressed object
// stream. The second font maps three CIDs to VIN, with different widths.
std::string modern() {
    std::string file = "%PDF-1.7\n";
    std::string xref = be(0, 1) + be(0, 4) + be(65535, 2);
    auto add = [&](int id, const std::string& obj) {
        xref += be(1, 1) + be(static_cast<unsigned>(file.size()), 4) + be(0, 2);
        file += std::to_string(id) + " 0 obj\n" + obj + "\nendobj\n";
    };
    add(1, "<< /Type /Catalog /Pages 2 0 R >>");
    std::string pairs, objects;
    auto member = [&](unsigned id, const std::string& value) {
        xref += be(2, 1) + be(9, 4) + be(id - 2, 2);
        pairs += std::to_string(id) + " " + std::to_string(objects.size()) + " ";
        objects += value + "\n";
    };
    member(
        2,
        "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 /MediaBox [10 20 610 820] "
        "/Resources << /Font << /F1 << /Type /Font /Subtype /Type1 /BaseFont /Courier >> /F2 5 0 R >> >> >>");
    member(3, "<< /Type /Page /Parent 2 0 R /Contents 7 0 R >>");
    member(4, "<< /Type /Page /Parent 2 0 R /Contents 8 0 R >>");
    add(5, "<< /Type /Font /Subtype /Type0 /Encoding /Identity-H /ToUnicode 6 0 R "
           "/DescendantFonts [<< /Subtype /CIDFontType2 /DW 600 /W [1 [700 300] 3 3 800] "
           "/FontDescriptor << /Ascent 800 /Descent -200 >> >>] >>");
    add(6, packed("3 beginbfchar <0001> <0056> <0002> <0049> <0003> <004e> endbfchar"));
    add(7, packed(R"(BT /F1 10 Tf 1 0 0 1 50 770 Tm (MPN: BX4508) Tj
    0 -20 TD (Pin Configuration) Tj T* (1) Tj 30 0 Td /F2 10 Tf [<0001> 100 <00020003>] TJ
    /F1 10 Tf -30 -20 Td (2 GND Ground) Tj ET)"));
    add(8, packed(R"(BT /F1 10 Tf 1 0 0 1 60 720 Tm (Absolute Maximum Ratings) Tj
    0 -20 TD [(VIN) -300 (-0.3 42 V)] TJ (IOUT 300 mA) '
    (Thermal Characteristics) ' (R_thetaJA 36.5 C/W) ' (R_thetaJC 7 C/W) '
    (Recommended land pattern) ' (Pads 1.5 mm by 2 mm) '
    (Layout Rules) ' (Keep feedback away from SW.) ' ET)"));
    auto container = packed(pairs + objects);
    container.insert(2, " /Type /ObjStm /N 3 /First " + std::to_string(pairs.size()));
    add(9, container);
    const auto offset = static_cast<unsigned>(file.size());
    xref += be(1, 1) + be(offset, 4) + be(0, 2);
    auto table = packed(xref);
    table.insert(2, " /Type /XRef /Size 11 /Root 1 0 R /W [1 4 2]");
    return file + "10 0 obj\n" + table + "\nendobj\nstartxref\n" + std::to_string(offset) + "\n%%EOF\n";
}

const Chunk& find_row(const Index& data, std::string_view excerpt) {
    auto it = std::find_if(data.chunks.begin(), data.chunks.end(),
                           [&](const auto& c) { return c.citation.excerpt == excerpt; });
    REQUIRE(it != data.chunks.end());
    return *it;
}

bool issue(const Index& data, std::string_view code) {
    return std::any_of(data.diagnostics.begin(), data.diagnostics.end(),
                       [&](const auto& d) { return d.code == code; });
}

TEST_CASE("Compressed pages, text matrices and CMaps preserve exact evidence through a cold reload",
          "[rag]") {
    Folder f;
    const auto bytes = modern();
    const auto path = f.project / "datasheets/nested/vendor.PDF";
    write_bytes(path, bytes);
    for (unsigned pass : {0, 1}) {
        const auto data = scan(f.sources);
        CHECK(data.parsed == 1 - pass);
        CHECK(data.cache_hits == pass);
        REQUIRE(data.diagnostics.empty());
        REQUIRE(data.chunks.size() == 14);
        const auto& pin = find_row(data, "1 VIN");
        CHECK(pin.kind == Kind::Pin);
        CHECK(pin.name == "VIN");
        CHECK(pin.pin_number == "1");
        const auto& a = pin.citation;
        CHECK(a.page == 1);
        CHECK(a.x0 == 50);
        CHECK(a.x1 == 97); // 80 + 7 - 1 + 3 + 8
        CHECK(a.y0 == 728);
        CHECK(a.y1 == 738);
        const auto& voltage = find_row(data, "VIN -0.3 42 V");
        CHECK(voltage.kind == Kind::AbsoluteMaximum);
        CHECK(voltage.minimum == -0.3);
        CHECK(voltage.maximum == 42);
        CHECK(voltage.unit == "V");
        CHECK(voltage.citation.page == 2);
        CHECK(voltage.citation.x1 == 135);
        const auto& current = find_row(data, "IOUT 300 mA");
        CHECK(current.kind == Kind::AbsoluteMaximum);
        CHECK(current.maximum == 300);
        CHECK(current.unit == "mA");
        const auto& ja = find_row(data, "R_thetaJA 36.5 C/W");
        CHECK(ja.kind == Kind::ThetaJA);
        CHECK(ja.typical == 36.5);
        CHECK(find_row(data, "R_thetaJC 7 C/W").kind == Kind::ThetaJC);
        CHECK(find_row(data, "Pads 1.5 mm by 2 mm").kind == Kind::LandPattern);
        CHECK(find_row(data, "Keep feedback away from SW.").kind == Kind::LayoutRule);
        for (const auto& row : data.chunks) {
            const auto& anchor = row.citation;
            CHECK(anchor.pdf_sha256 == kr::input_sha256(bytes));
            CHECK(anchor.pdf_path == path);
            auto view = resolve(data, anchor, 600, 800);
            REQUIRE(view.error.empty());
            REQUIRE(view.crop);
            CHECK(view.page == anchor.page);
            CHECK(view.pdf_bytes == bytes);
            CHECK(view.crop->left < view.crop->right);
            CHECK(view.crop->top < view.crop->bottom);
        }
        for (int scale : {1, 2}) {
            auto crop = compute_viewer_crop(pin, 600, 800, scale);
            REQUIRE(crop);
            CHECK(crop->left == 40 * scale);
            CHECK(crop->right == 87 * scale);
            CHECK(crop->top == 82 * scale);
            CHECK(crop->bottom == 92 * scale);
        }
        auto fake = a;
        fake.page = 2;
        CHECK(resolve(data, fake, 600, 800).error == "unknown_citation");
        CHECK(resolve(data, a, 0, 800).error == "invalid_crop");
    }
}

TEST_CASE("Explicit metrics, spacing, rise, scale and rotated CTMs bound every advance cell", "[rag]") {
    auto objects = tree({R"(q 0 2 -2 0 400 20 cm BT /F1 10 Tf 50 Tz 1 Tc 2 Tw 2 Ts
        1 0 0 1 20 100 Tm [-200 (A A)] TJ ET Q)"});
    std::string widths;
    for (int i = 32; i <= 65; ++i) widths += "500 ";
    objects[3] = "<< /Type /Font /Subtype /TrueType /FirstChar 32 /LastChar 65 /Widths [" + widths +
                 "] /FontDescriptor << /Ascent 800 /Descent -200 >> >>";
    auto pdf = extract(file_bytes(objects));
    REQUIRE(pdf.spans.size() == 1);
    // Leading adjustment +1, three 2.5 cells, two 0.5 gaps and one 1.0 word gap.
    CHECK(pdf.spans.front().box == Box{180, 62, 200, 81});
    objects[3] = "<< /Type /Font /Subtype /TrueType /Widths [] >>";
    const auto unknown = extract(file_bytes(objects));
    REQUIRE(unknown.spans.size() == 1);
    CHECK_FALSE(unknown.spans.front().box);
}

TEST_CASE("Cache uses bytes, rejects stale citations and follows renames without parsing", "[rag]") {
    Folder f;
    const auto path = f.drop / "parts/A.pdf";
    auto bytes = file_bytes(tree(regulator));
    write_bytes(path, bytes);
    const auto data = scan(f.sources);
    REQUIRE(data.parsed == 1);
    REQUIRE_FALSE(data.chunks.empty());
    const auto a = data.chunks.front().citation;
    const auto timestamp = fs::last_write_time(path);
    bytes.replace(bytes.find("42 V"), 4, "43 V");
    write_bytes(path, bytes);
    fs::last_write_time(path, timestamp);
    CHECK(resolve(data, a, 612, 792).error == "source_changed");
    auto fresh = scan(f.sources);
    CHECK(fresh.parsed == 1);
    CHECK(find_row(fresh, "VIN -0.3 43 V").maximum == 43);
    const auto renamed = f.drop / "new.pdf";
    fs::rename(path, renamed);
    CHECK(resolve(data, a, 612, 792).error == "missing_or_unreadable_pdf");
    auto hit = scan(f.sources);
    CHECK(hit.parsed == 0);
    CHECK(hit.cache_hits == 1);
    CHECK(hit.chunks.at(0).citation.pdf_path == renamed);
    for (auto& entry : fs::directory_iterator(f.cache)) write_bytes(entry.path(), "broken");
    CHECK(scan(f.sources).parsed == 1);
    fs::remove(renamed);
    CHECK(scan(f.sources).chunks.empty());
}

TEST_CASE("BM25 and BOM and pin filters select cited rows without inference", "[rag]") {
    Folder f;
    write_bytes(
        f.drop / "parts/ZZ-123.pdf",
        file_bytes(
            tree({"BT /F1 10 Tf 20 100 Td (VIN) Tj 0 -20 Td (noise low) Tj 0 -20 Td (noise noise) Tj ET"})));
    write_bytes(f.drop / "parts/chip.pdf", modern());
    write_bytes(f.drop / "ignore.txt", "VIN");
    auto data = scan(f.sources);
    CHECK(data.parsed == 2);
    auto hits = query(data, {"pin 1 VIN", "bx-4508"});
    REQUIRE_FALSE(hits.empty());
    CHECK(hits.front().chunk.pin_number == "1");
    const auto rating = query(data, {"VIN absolute maximum", "BX4508"});
    REQUIRE_FALSE(rating.empty());
    CHECK(rating.front().chunk.maximum == 42);
    auto exact = query(data, {"", "BX4508", "2"});
    REQUIRE(exact.size() == 1);
    CHECK(exact.front().chunk.name == "GND");
    CHECK(query(data, {"", "BX4508", "3"}).empty());
    CHECK(query(data, {"VIN", "BX450"}).empty());
    CHECK(query(data, {"VIN", "*"}).empty());
    CHECK(query(data, {"undefined"}).empty());
    CHECK(query(data, {""}).empty());
    CHECK(query(data, {"VIN", "", "", 0}).empty());
    CHECK(query(data, {"VIN", "ZZ123"}).size() == 1);
    const auto repeated = query(data, {"noise"});
    REQUIRE(repeated.size() == 2);
    CHECK(repeated.front().chunk.citation.excerpt == "noise noise");
    CHECK(query(data, {"BX-4508"}).size() == 10);
    auto part = query(data, {"BX4508", "", "", 1});
    REQUIRE(part.size() == 1);
    CHECK(part.front().chunk.mpn == "BX4508");
    auto bad = exact.front().chunk;
    bad.citation.x1 = bad.citation.x0;
    data.chunks = {bad};
    CHECK(query(data, {"GND"}).empty());
    CHECK_FALSE(compute_viewer_crop(bad, 612, 792));
    bad.citation.x1 = std::numeric_limits<double>::infinity();
    CHECK_FALSE(compute_viewer_crop(bad, 612, 792));
}

TEST_CASE("No fabricated pins for invisible, scanned, incomplete or broken PDF input", "[rag]") {
    Folder f;
    const auto pages = tree({"BT /F1 10 Tf 50 400 Td (Pin Configuration) Tj 0 -20 Td 3 Tr (1 VIN) Tj ET"});
    write_bytes(f.drop / "hidden.pdf", file_bytes(pages));
    write_bytes(f.drop / "bad.pdf", "broken");
    write_bytes(f.drop / "truncated.pdf", "%PDF-1.7\n");
    write_bytes(f.drop / "encrypted.pdf", file_bytes(pages, "/Encrypt 2 0 R"));
    write_bytes(f.drop / "new.pdf", "%PDF-1.9\n%%EOF");
    write_bytes(f.drop / "blank.pdf", file_bytes(tree({"BT ET"})));
    auto images = tree({"q /Im Do Q"});
    images[2].insert(images[2].find("/Font"), "/XObject << /Im 7 0 R >> ");
    images.push_back(stream("\xff", "/Type /XObject /Subtype /Image /Width 1 /Height 1"));
    write_bytes(f.drop / "scan.pdf", file_bytes(images));
    for (unsigned pass : {0, 1}) {
        auto data = scan(f.sources);
        CHECK(data.cache_hits == 7 * pass);
        CHECK(data.parsed == 7 * (1 - pass));
        CHECK(data.diagnostics.size() == 7);
        for (auto code : {"unresolved_geometry_or_text", "invalid_pdf", "truncated_pdf", "encrypted_pdf",
                          "unsupported_pdf", "no_text", "needs_ocr"}) {
            CAPTURE(code);
            CHECK(issue(data, code));
        }
        CHECK(query(data, {"VIN"}).empty());
        REQUIRE(data.chunks.size() == 1);
        CHECK(data.chunks.front().kind == Kind::Text);
    }
}

TEST_CASE("Discovery rejects traversal, unsafe ancestors, cache redirects and network spellings", "[rag]") {
    Folder f;
    for (const fs::path& path : std::vector<fs::path>{"//server/share", R"(\\host\share)", "https://invalid/",
                                                      f.drop / ".." / "project", f.root / "missing"}) {
        auto data = scan({path, {}, {}});
        CHECK(data.parsed == 0);
        CHECK(issue(data, "unsafe_or_missing_directory"));
    }
    CHECK(issue(scan({{}, f.root / "..", {}}), "unsafe_or_missing_directory"));
    const auto real = f.root / "outside.pdf";
    write_bytes(real, modern());
    std::error_code ec;
    fs::create_symlink(real, f.drop / "linked.pdf", ec);
#ifdef _WIN32
    if (ec) SKIP("Symlink creation requires Windows Developer Mode");
#endif
    REQUIRE_FALSE(ec);
    fs::create_directory_symlink(f.project, f.drop / "link");
    fs::create_directory_symlink(f.cache, f.root / "redirect");
    auto data = scan({f.drop, {}, f.root / "redirect"});
    CHECK(data.parsed == 0);
    CHECK(issue(data, "unsafe_path"));
    CHECK(issue(data, "unsafe_or_missing_cache"));
    CHECK(issue(scan({f.drop / "link" / "datasheets", {}, {}}), "unsafe_or_missing_directory"));
    CHECK(issue(scan({f.drop, {}, f.drop}), "unsafe_or_missing_cache"));
}

TEST_CASE("The watch publishes a complete initial snapshot on a worker thread", "[rag]") {
    Folder f;
    write_bytes(f.drop / "part.pdf", file_bytes(tree(compressed, "/Filter /FlateDecode")));
    REQUIRE_THROWS_AS(Watch(f.sources, {}), std::invalid_argument);
    std::promise<std::shared_ptr<const Index>> ready;
    auto future = ready.get_future();
    std::promise<std::shared_ptr<const Index>> updated;
    auto second = updated.get_future();
    bool first = true;
    Watch watch(
        f.sources,
        [&](auto result) {
            (first ? ready : updated).set_value(std::move(result));
            first = false;
        },
        std::chrono::hours(1));
    auto data = future.get();
    REQUIRE(data->parsed == 1);
    CHECK(find_row(*data, "3 EN Input Regulator enable").kind == Kind::Pin);
    CHECK(query(*data, {"secret"}).empty());
    write_bytes(f.drop / "new.pdf", modern());
    watch.refresh();
    auto fresh = second.get();
    CHECK(fresh->cache_hits == 1);
    CHECK(fresh->parsed == 1);
    CHECK(fresh->chunks.size() == data->chunks.size() + 14);
}
TEST_CASE("Standalone thermal rows and pad dimensions keep their own evidence", "[rag]") {
    Folder f;
    const auto pdf = file_bytes(tree({R"(BT /F1 10 Tf 50 700 Td 20 TL
        (Pin Table) Tj (1 VIN Power) ' (Recommended Footprint) ' (2 mm pad pitch) '
        (R_thetaJA 20 C/W) ' (R_thetaJA 30 C/W) ' (R_thetaJC 8 K/W) ' ET)"}));
    write_bytes(f.drop / "part.pdf", pdf);
    auto data = scan({f.drop, {}, {}});
    REQUIRE(data.chunks.size() == 7);
    CHECK(find_row(data, "2 mm pad pitch").kind == Kind::LandPattern);
    CHECK(query(data, {"", "", "2"}).empty());
    CHECK(find_row(data, "R_thetaJA 20 C/W").typical == 20);
    CHECK(find_row(data, "R_thetaJA 30 C/W").typical == 30);
    CHECK(find_row(data, "R_thetaJC 8 K/W").kind == Kind::ThetaJC);
    CHECK(find_row(data, "R_thetaJC 8 K/W").unit == "K/W");
    CHECK(query(data, {"thermal resistance"}).size() == 3);
}

TEST_CASE("Invalid cache payloads cannot inject results or hide parse failures", "[rag]") {
    Folder f;
    const auto bytes = modern();
    const auto hash = kr::input_sha256(bytes);
    write_bytes(f.drop / "a.pdf", bytes);
    const auto file = f.cache / ("rag-v2-" + hash + ".bin");
    write_bytes(file, kr::input_sha256(hash) + hash);
    auto data = scan(f.sources);
    CHECK(data.parsed == 1);
    REQUIRE(data.chunks.size() == 14);
    fs::remove(file);
    REQUIRE(fs::create_directory(file));
    auto retry = scan(f.sources);
    CHECK(issue(retry, "cache_write_failed"));
    CHECK(retry.chunks.size() == 14);
    const auto big = f.drop / "big.pdf";
    write_bytes(big, "");
    fs::resize_file(big, kr::pdf_datasheet::Limits{}.max_file_bytes + 1);
    CHECK(issue(scan(f.sources), "unreadable_or_too_large"));
}

} // namespace

TEST_CASE("Three replays centre every verified cell and retain the exact source bytes", "[rag]") {
    Folder folder;
    const auto path = folder.drop / "BX4508.pdf";
    const auto bytes = modern();
    write_bytes(path, bytes);
    std::vector<CitationAnchor> expected;
    for (int pass = 0; pass < 3; ++pass) {
        auto index = scan(folder.sources);
        REQUIRE(index.chunks.size() == 14);
        CHECK(index.parsed == (pass == 0 ? 1 : 0));
        std::vector<CitationAnchor> anchors;
        for (const auto& row : index.chunks) {
            auto& a = anchors.emplace_back(row.citation);
            auto zoom = zoom_to(row, 640, 240);
            REQUIRE(zoom);
            const auto [left, top, right, bottom] = zoom->project(a);
            CHECK(std::abs(left + right - 640) < 1e-8);
            CHECK(std::abs(top + bottom - 240) < 1e-8);
            CHECK(left > 0);
            CHECK(top > 0);
            CHECK(std::abs(right - left - zoom->scale * (a.x1 - a.x0)) < 1e-8);
            CHECK(std::abs(bottom - top - zoom->scale * (a.y1 - a.y0)) < 1e-8);
            CHECK(resolve(index, a, 640, 240).pdf_bytes == bytes);
        }
        if (!pass) expected = anchors;
        CHECK(anchors == expected);
        auto pin = find_row(index, "1 VIN");
        CHECK(pin.baseline == 730);
        auto zoom = zoom_to(pin, 640, 240);
        REQUIRE(zoom);
        CHECK(zoom->scale == 8);
        CHECK(zoom->project(pin.citation) == Box{132, 80, 508, 160});
        CHECK_FALSE(zoom_to(pin, 0, 240));
        pin.citation.x1 = pin.citation.x0;
        CHECK_FALSE(zoom_to(pin, 640, 240));
        CHECK(resolve(index, pin.citation, 640, 240).error == "unknown_citation");
    }
    CHECK(issue(read_pdf(folder.root / "missing.pdf"), "missing_or_unreadable_pdf"));
    CHECK(issue(read_pdf("https://example.invalid/a.pdf"), "missing_or_unreadable_pdf"));
}

TEST_CASE("A watch without writable storage retains unchanged PDFs across refreshes", "[rag]") {
    Folder folder;
    folder.sources.cache_directory.clear();
    const auto path = folder.drop / "chip.pdf";
    write_bytes(path, modern());
    std::promise<std::shared_ptr<const Index>> ready[3];
    unsigned step = 0;
    Watch watch(folder.sources, [&](auto index) { ready[step++].set_value(index); }, std::chrono::hours(1));
    REQUIRE(ready[0].get_future().get()->parsed == 1);
    fs::rename(path, folder.drop / "chip2.pdf");
    watch.refresh();
    auto cached = ready[1].get_future().get();
    CHECK(cached->parsed == 0);
    CHECK(cached->cache_hits == 1);
    REQUIRE(cached->chunks.at(0).citation.pdf_path.filename() == "chip2.pdf");
    fs::remove(folder.drop / "chip2.pdf");
    watch.refresh();
    CHECK(ready[2].get_future().get()->chunks.empty());
}

TEST_CASE("The desktop BOM audit withholds numeric rows without PDF geometry", "[rag]") {
    Folder folder;
    const auto path = folder.project / "datasheets/BX4508.pdf";
    const std::vector<kr::bom_datasheet::Component> parts{
        {"U1", "BX4508", "", {"VIN"}, 3, {{"VIN", 60}}}};
    auto audit = [&] { return kr::bom_datasheet::index(folder.project, parts, {}, {}, true); };
    write_bytes(path, file_bytes(tree(regulator)));
    auto located = audit();
    REQUIRE(located.records.size() == 1);
    CHECK(located.records.front().abs_max_ratings.front().text == "VIN -0.3 42 V");
    for (const auto& finding : located.components.front().findings) REQUIRE(finding.baseline);
    write_bytes(path, file_bytes(tree({"BT 18 TL (Pin Configuration) Tj (1 VIN) ' "
                                      "(Absolute Maximum Ratings) ' (VIN 5 V) ' (R_thetaJA 41 C/W) ' ET"})));
    auto refused = audit();
    CHECK(refused.records.empty());
    REQUIRE(refused.components.front().findings.size() == 1);
    CHECK(refused.components.front().findings.front().code == "no_cited_facts");
}
