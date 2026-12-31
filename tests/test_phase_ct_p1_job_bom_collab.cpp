// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_activebom_dblib_collab.hpp"
#include "kr/gui_output_job_studio.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>
#include <zlib.h>

#include <algorithm>
#include <fstream>
#include <limits>
#include <sstream>

namespace {
using namespace kr;
using namespace kr::studio;
using namespace kr::workbench;
using std::string;
namespace fs = std::filesystem;

struct Scratch {
    fs::path dir;
    Scratch() {
        for (int i = 0; i < 100; ++i) {
            dir = fs::temp_directory_path() / ("studio-" + std::to_string(i));
            if (fs::create_directory(dir)) return;
        }
        throw std::runtime_error("No scratch directory");
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
};

string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}
string replace(string value, const string& before, const string& after) {
    const auto pos = value.find(before);
    REQUIRE(pos != string::npos);
    return value.replace(pos, before.size(), after);
}

fs::path fixture() {
    const auto root = fs::path(KR_SOURCE_DIR) / "tests/fixtures/fab_drawings";
    for (const auto& f : fs::directory_iterator(root))
        if (f.path().stem() == "four") return f.path();
    throw std::runtime_error("Missing four-layer drawing fixture");
}

DrawingSource source() {
    return {read(fixture()), read(fixture().parent_path() / "kr_drawing.json"), "Full", {}};
}

TEST_CASE("Pipeline schema, validation and branching history", "[studio]") {
    JobEditor edit;
    CHECK_FALSE(edit.undo());
    edit.add({"plots", Output::Gerber, {"Full"}, {}});
    edit.add({"assembly", Output::Bom, {"Lite"}, {}});
    edit.move(1, 0);
    edit.bind(1, "Lite", true);
    edit.layers(1, {"F.Cu", "B.Cu"});
    const auto saved = edit.steps();
    const auto bytes = hrjob(saved);
    CHECK(parse_hrjob(bytes) == saved);
    CHECK(hrjob(parse_hrjob(bytes)) == bytes);
    edit.bind(1, "Full", false);
    edit.remove(0);
    CHECK(edit.undo());
    CHECK(edit.undo());
    CHECK(edit.steps() == saved);
    CHECK(edit.redo());
    CHECK(edit.redo());
    CHECK_FALSE(edit.redo());
    CHECK(edit.undo());
    edit.move(0, 1);
    CHECK_FALSE(edit.redo());
    CHECK_THROWS(edit.add(saved.front()));
    CHECK_THROWS(edit.remove(20));
    CHECK_THROWS(edit.bind(0, "Lite", false));
    CHECK_THROWS(parse_hrjob("{"));
    CHECK_THROWS(parse_hrjob(replace(bytes, "version\":1", "version\":2")));
    CHECK_THROWS(parse_hrjob(replace(bytes, "gerber", "unknown")));
    CHECK_THROWS(parse_hrjob(replace(bytes, "\"Full\"", "\"Lite\"")));
    CHECK_THROWS(parse_hrjob(replace(bytes, "plots", "../unsafe")));
    CHECK_THROWS(parse_hrjob(replace(bytes, "\"layers\"", "\"extra\"")));
}

TEST_CASE("Associative preview invalidates on geometry, drill, material and variant changes", "[studio]") {
    DrawingStudio studio;
    auto s = source();
    CHECK(studio.dirty(s));
    const auto first = studio.preview(s);
    CHECK(studio.current(s).releasable());
    CHECK(studio.preview(s).pdf == first.pdf);
    for (const auto& [before, after] :
         std::map<string, string>{{"end 60 50", "end 61 50"}, {"drill 0.3", "drill 0.32"}, {"FR4", "FR5"}}) {
        auto next = s;
        next.board = replace(next.board, before, after);
        REQUIRE(studio.dirty(next));
        CHECK_THROWS(studio.current(next));
        CHECK(studio.preview(next).record != first.record);
        CHECK_FALSE(studio.dirty(next));
    }
    s.variant = "Lite";
    CHECK_THROWS(studio.preview(s));
    s.drawing_template = replace(s.drawing_template, "Full", "Lite");
    s.approved_record = first.record;
    const auto& lite = studio.preview(s);
    REQUIRE(lite.releasable());
    CHECK_FALSE(lite.changed.empty());
    CHECK(lite.svg.at("bottom").find("D1  DNP") != string::npos);
    CHECK(lite.svg.at("bottom").find("D1  FIT") == string::npos);
    CHECK(lite.svg.at("bottom").find("Inspect after reflow") == string::npos);
    s.board = replace(s.board, "(rev \"B\")", "");
    CHECK_FALSE(studio.preview(s).releasable());
    CHECK_THROWS(studio.current(s));
}

void check_pdf(const string& pdf, const string& html) {
    REQUIRE(pdf.starts_with("%PDF-1.4"));
    REQUIRE(pdf.ends_with("%%EOF\n"));
    const auto trailer = pdf.rfind("startxref\n");
    REQUIRE(trailer != string::npos);
    const auto xref = std::stoull(pdf.substr(trailer + 10));
    REQUIRE(pdf.substr(xref, 4) == "xref");
    std::istringstream entries(pdf.substr(xref));
    string token;
    unsigned first = 1, count = 0;
    entries >> token >> first >> count;
    REQUIRE(first == 0);
    REQUIRE(count >= 7);
    for (unsigned i = 0; i < count; ++i) {
        std::size_t offset = 0;
        int generation = 0;
        REQUIRE(bool(entries >> offset >> generation >> token));
        if (i) {
            CHECK(token == "n");
            CHECK(pdf.substr(offset).starts_with(std::to_string(i) + " 0 obj"));
        }
    }
    entries >> token;
    CHECK(token == "trailer");
    REQUIRE(pdf.find("/EmbeddedFiles") != string::npos);
    const auto start = pdf.find("/FlateDecode /Length ");
    REQUIRE(start != string::npos);
    const auto length = std::stoul(pdf.substr(start + 21));
    const auto data = pdf.find("stream\n", start) + 7;
    REQUIRE(data + length <= pdf.size());
    string scene(1 << 20, '\0');
    uLongf size = scene.size();
    REQUIRE(uncompress(reinterpret_cast<Bytef*>(scene.data()), &size,
                       reinterpret_cast<const Bytef*>(pdf.data() + data), length) == Z_OK);
    scene.resize(size);
    CHECK(html.find(scene) != string::npos);
    for (const auto* pattern : {"http:", "https:", "<link", "<script ", "src=", "fetch("})
        CHECK(html.find(pattern) == string::npos);
    for (const auto* pattern : {"onpointermove", "onwheel", "Explode", "getContext"})
        CHECK(html.find(pattern) != string::npos);
}

TEST_CASE("Variant release is byte stable and accepted by the order gate", "[studio]") {
    auto s = source();
    s.variant = "Lite";
    s.drawing_template = replace(s.drawing_template, "Full", "Lite");
    GuiDocument document;
    document.open(fixture());
    const auto design = document.snapshot();
    std::map<string, DrawingStudio> previews;
    previews["Lite"].preview(s);
    const Pipeline p{{"copper", Output::Gerber, {"Lite"}, {"F.Cu", "B.Cu"}},
                     {"holes", Output::Drill, {"Lite"}, {}},
                     {"product", Output::Ipc2581, {"Lite"}, {}},
                     {"package", Output::Odb, {"Lite"}, {}},
                     {"bom", Output::Bom, {"Full", "Lite"}, {}},
                     {"place", Output::Cpl, {"Full", "Lite"}, {}},
                     {"sheets", Output::Drawings, {"Lite"}, {}},
                     {"pdf", Output::AssemblyPdf, {"Lite", "Full"}, {}},
                     {"html", Output::AssemblyHtml, {"Lite", "Full"}, {}}};
    Fabricator adapter = [](const JobRequest& job, const GuiDesign& input,
                            const AssemblyVariantReport& report) {
        CHECK(job.document_id == input_sha256(input.board));
        REQUIRE(report.parts.size() == 1);
        CHECK(report.parts.front().reference == "J1");
        CHECK(job.args.at(1) == "Lite");
        if (job.args.front() == "gerber") CHECK(job.args.at(2) == "B.Cu");
        return Files{{"payload.bin", serialize_job_request(job)}};
    };
    CHECK_THROWS(run(p, design));
    const auto first = run(p, design, previews, {{"Lite", s}}, adapter);
    const auto repeat = run(parse_hrjob(hrjob(p)), design, previews, {{"Lite", s}}, adapter, first.files);
    REQUIRE(first.files == repeat.files);
    CHECK(first.manifest_sha256 == input_sha256(first.files.at("jobset-manifest.json")));
    for (const auto& item : repeat.review)
        CHECK(item.change == OrderChange::Unchanged);
    for (const auto& suffix : {string("bom.csv"), string("cpl.csv")}) {
        const string dir = suffix == "bom.csv" ? "bom/variant-" : "place/variant-";
        const auto& lite = first.files.at(dir + "Lite/" + suffix);
        CHECK(lite.find("D1") == string::npos);
        CHECK(lite.find("J1") != string::npos);
        CHECK(first.files.at(dir + "Full/" + suffix).find("D1") != string::npos);
    }
    for (const string variant : {"Lite", "Full"})
        check_pdf(first.files.at("pdf/variant-" + variant + "/assembly.pdf"),
                  first.files.at("html/variant-" + variant + "/assembly.html"));
    CHECK(first.files.at("html/variant-Full/assembly.html") !=
          first.files.at("html/variant-Lite/assembly.html"));
    Scratch tmp;
    const auto root = tmp.dir / "release";
    OrderScanOptions scan;
    for (const auto& item : first.review) {
        scan.classifications[item.path] = item.category;
        fs::create_directories((root / item.path).parent_path());
        std::ofstream(root / item.path, std::ios::binary) << first.files.at(item.path);
    }
    OrderFileGate gate(root, scan);
    for (const auto& item : gate.files())
        gate.approve(item.path, "Reviewed", "2026-01-01T00:00:00Z");
    OrderExportOptions options;
    options.release_jobset_sha256 = first.manifest_sha256;
    const auto manifest = gate.export_approved_package(tmp.dir / "approved", options);
    CHECK(verify_approved_package(tmp.dir / "approved", manifest));
    const auto changed = tmp.dir / fixture().filename();
    std::ofstream(changed) << replace(s.board, "end 60 50", "end 64 50");
    document.open(changed);
    CHECK_THROWS(run({p.at(6)}, document.snapshot(), previews, {{"Lite", s}}));
    const auto diff = run({p.at(4)}, document.snapshot(), {}, {}, {}, first.files);
    CHECK(std::any_of(diff.review.begin(), diff.review.end(),
                      [](const auto& f) { return f.change == OrderChange::Modified; }));
    CHECK(std::any_of(diff.review.begin(), diff.review.end(),
                      [](const auto& f) { return f.change == OrderChange::Removed; }));
}

TEST_CASE("Long assembly tables paginate and preserve the compressed scene", "[studio]") {
    Scratch tmp;
    auto board = read(fixture());
    const auto first = board.find("(footprint");
    const auto last = board.find("(footprint", first + 1);
    REQUIRE(last != string::npos);
    const auto pattern = board.substr(first, last - first);
    string extra;
    for (int i = 10; i < 26; ++i) {
        const auto id = std::to_string(i);
        auto fp = replace(pattern, "J1", "J" + id);
        fp = replace(fp, "cc000000", "cc0000" + id);
        fp = replace(fp, "bb000000", "bb00" + id + "00");
        fp = replace(fp, "bb000000", "bb00" + id + "00");
        fp = replace(fp, "(attr through_hole)", "(property \"MPN\" \"P" + id + "\") (attr through_hole)");
        extra += fp;
    }
    board.insert(first, extra);
    const auto input = tmp.dir / fixture().filename();
    std::ofstream(input) << board;
    GuiDocument document;
    document.open(input);
    const auto release =
        run({{"pdf", Output::AssemblyPdf, {""}, {}}, {"web", Output::AssemblyHtml, {""}, {}}},
            document.snapshot());
    const auto& pdf = release.files.at("pdf/base/assembly.pdf");
    CHECK(pdf.find("/Count 2 ") != string::npos);
    check_pdf(pdf, release.files.at("web/base/assembly.html"));
}

TemplateApproval approval() {
    return {1, "reviewer", "symbol", "land pattern", {{"1", "input"}, {"2", "ground"}}, true};
}
Component part(const string& key) {
    const auto a = approval();
    return {key,
            "MPN-" + key,
            "Works, \"West\"",
            "P2",
            "50 V",
            "1 W",
            "85 C",
            "Active",
            input_sha256(a.symbol_bytes),
            input_sha256(a.footprint_bytes),
            pinout_digest(a.pins),
            true,
            true,
            1,
            2000,
            {400, 300, 200, 100},
            {}};
}

TEST_CASE("Managed components require complete approved and verified revisions", "[workbench]") {
    DbLib db;
    auto component = part("A");
    auto a = approval();
    for (auto field : {&Component::mpn, &Component::manufacturer, &Component::voltage, &Component::power,
                       &Component::temperature, &Component::lifecycle, &Component::symbol_sha256}) {
        auto invalid = component;
        (invalid.*field).clear();
        CHECK_THROWS(db.commit(invalid, a));
    }
    a.lifecycle_approved = false;
    CHECK_THROWS(db.commit(component, a));
    a = approval();
    a.footprint_bytes += "changed";
    CHECK_THROWS(db.commit(component, a));
    a = approval();
    a.pins.at("1") = "other";
    CHECK_THROWS(db.commit(component, a));
    CHECK(db.parts().empty());
    a = approval();
    db.commit(component, a);
    CHECK_THROWS(db.commit(component, a));
    component.revision = 2;
    component.mpn = "New";
    CHECK_THROWS(db.commit(component, a));
    a.revision = 2;
    db.commit(component, a);
    CHECK(db.parts().at("A") == component);
    CHECK_THROWS(pinout_digest({}));
    CHECK_THROWS(pinout_digest({{"1", ""}}));
}

TEST_CASE("Explicit CSV, SQLite and local Git snapshots agree and failed imports are atomic", "[workbench]") {
    Scratch tmp;
    const auto git = tmp.dir / "parts.git", sql = tmp.dir / "parts.db";
    DbLib db, loaded;
    auto a = part("A");
    a.approved = {"B", "C"};
    db.commit(a, approval());
    db.commit(part("B"), approval());
    const auto original = db.csv();
    loaded.refresh_csv(original);
    CHECK(db.parts() == loaded.parts());
    CHECK_THROWS(loaded.refresh_csv("invalid"));
    CHECK_THROWS(loaded.refresh_csv(original + original.substr(original.find('\n') + 1)));
    CHECK_THROWS(loaded.refresh_csv(replace(original, "\"2000\"", "\"-1\"")));
    CHECK_THROWS(loaded.refresh_sqlite(sql));
    CHECK(loaded.csv() == original);
    db.save_sqlite(sql);
    loaded.refresh_sqlite(sql);
    CHECK(loaded.csv() == original);
    const auto initial = db.save_git(git);
    db.commit(part("C"), approval());
    db.save_sqlite(sql);
    loaded.refresh_sqlite(sql);
    CHECK(loaded.csv() == db.csv());
    const auto latest = db.save_git(git);
    REQUIRE(initial != latest);
    loaded.refresh_git(git, initial);
    CHECK(loaded.csv() == original);
    loaded.refresh_git(git);
    CHECK(loaded.csv() == db.csv());
    CHECK_THROWS(loaded.refresh_git(git, "invalid"));
    const auto snapshot = loaded.snapshot("2026-01-01T00:00:00Z");
    REQUIRE(snapshot.find("A"));
    CHECK(std::get<string>(snapshot.find("A")->at(parts_db::Field::MPN)) == a.mpn);
    CHECK(parts_db::Snapshot::from_json(snapshot.json()).snapshot_sha256() == snapshot.snapshot_sha256());
}

TEST_CASE("Stock and prices cover all placements and alternates are checked again at swap time",
          "[workbench]") {
    DbLib db;
    auto c = part("A");
    c.approved = {"B", "C", "D", "absent"};
    db.commit(c, approval());
    auto b = part("B");
    db.commit(b, approval());
    auto cheap = part("C");
    cheap.prices = {70, 60, 50, 40};
    db.commit(cheap, approval());
    auto other = part("D");
    auto different = approval();
    different.pins["2"] = "power";
    other.pinout_sha256 = pinout_digest(different.pins);
    db.commit(other, different);
    ActiveBom model({{"U1", "s1", "p1", "A", c.pinout_sha256}, {"U2", "s2", "p2", "A", c.pinout_sha256}});
    CHECK(model.probe("s1").pcb_id == "p1");
    CHECK(model.probe("p1").refdes == "U1");
    for (const auto& [qty, expected] : std::map<int, int>{{1, 400}, {5, 300}, {50, 200}, {500, 100}}) {
        const auto row = model.rows(db, qty).front();
        CHECK(row.unit_micros == expected);
        CHECK(row.extended_micros == qty * expected);
        CHECK(row.light == Light::Green);
        CHECK(row.alternates == std::vector<string>{"C", "B"});
    }
    CHECK(model.rows(db, 1001).front().light == Light::Red);
    CHECK_THROWS(model.rows(db, 0));
    CHECK_THROWS(model.rows(db, std::numeric_limits<std::int64_t>::max()));
    const auto date = std::chrono::year(2026) / 1 / 1;
    const auto pinmap = approval().pins;
    const VariantCostRequest order{1500, "local", "USD", date, date};
    const std::map<string, AssemblyPinMap> mappings{{"A", pinmap}, {"B", pinmap}, {"C", pinmap}};
    CHECK(model.allocate(db, order, date, mappings).status == AssemblyStockStatus::Complete);
    CHECK(model.allocate(db, order, date - std::chrono::years(1), mappings).status ==
          AssemblyStockStatus::Shortage);
    CHECK_THROWS(model.allocate(db, order, date, {{"A", different.pins}}));
    CHECK(model.cost(db, {5, "local", "USD", date, date}, date).total_micros == 3000);
    CHECK(model.plm(db, "B", "Lite", 5).lines().at("p1").unit_cost_micros == 300);
    CHECK_THROWS(model.substitute(db, "U1", "D"));
    CHECK_THROWS(model.substitute(db, "s1", "C", 2001));
    CHECK(model.probe("U1").key == "A");
    const auto saved = db.csv();
    ComplianceReport audit;
    CHECK(model.rows(db, 1, &audit).front().light == Light::Red);
    PartCompliance pass;
    pass.part = {c.manufacturer, c.mpn, c.package};
    pass.rohs.status = pass.reach.status = ComplianceStatus::Pass;
    audit.fitted.push_back({"U1", "p1", pass});
    CHECK(model.rows(db, 1, &audit).front().light == Light::Green);
    for (const string life : {"NRND", "EOL", "Obsolete"}) {
        db.refresh_csv(replace(saved, "Active", life));
        CHECK(model.rows(db, 1).front().light == (life == "NRND" ? Light::Amber : Light::Red));
    }
    db.refresh_csv(replace(saved, "\"1\",\"1\",\"1\",\"2000\"", "\"0\",\"0\",\"1\",\"2000\""));
    CHECK(model.rows(db, 1).front().alerts.size() == 2);
    db.refresh_csv(replace(saved, c.pinout_sha256, other.pinout_sha256));
    CHECK(model.rows(db, 1).front().light == Light::Red);
    CHECK_THROWS(model.substitute(db, "p1", "C"));
    db.refresh_csv(saved);
    model.substitute(db, "p1", "C");
    CHECK(model.probe("s1").key == "C");
    CHECK(model.probe("s2").key == "A");
}

TEST_CASE("Lease expiry, exact comment anchors and causal resolution", "[review]") {
    using namespace collab;
    ReviewSession local("a", "board"), peer("b", "board");
    const auto left = local.acquire({"a", BBoxMm{0, 0, 10, 10}, "", "F.Cu", 4});
    CHECK(left.overlapping_peers.empty());
    CHECK(local.acquire({"b", BBoxMm{12, 4, 16, 8}, "", "F.Cu", 2}).overlapping_peers.empty());
    CHECK(local.acquire({"b", BBoxMm{6, 4, 16, 8}, "", "F.Cu", 2}).overlapping_peers.contains("a"));
    CHECK_FALSE(local.release("b", left.id));
    local.advance(2);
    REQUIRE(local.leases().size() == 1);
    CHECK(local.release("a", left.id));
    CHECK(local.leases().empty());
    local.comment("thread", {-1, 700}, "U1", "Move to edge");
    CHECK_THROWS(local.comment("thread", {0, 700}, "U1", "Different anchor"));
    local.edit({"U1", MoveComponent{{1, 2}}});
    auto remote = peer.edit({"U1", MoveComponent{{3, 4}}});
    CHECK(local.receive(remote) == Receipt::Accepted);
    CHECK(local.receive(remote) == Receipt::Duplicate);
    REQUIRE(local.board().conflicts.size() == 1);
    const auto conflict = local.board().conflicts.front();
    local.resolve(conflict, Decision::Defer);
    CHECK(local.board().conflicts.size() == 1);
    CHECK_THROWS(local.resolve(conflict, Decision::Merge));
    for (const auto decision : {Decision::AcceptLocal, Decision::AcceptPeer, Decision::Merge}) {
        auto copy = local;
        copy.resolve(conflict, decision, Edit{"U1", MoveComponent{{5, 6}}});
        const auto state = copy.board();
        CHECK(state.conflicts.empty());
        REQUIRE(state.edits.size() == 1);
        CHECK(std::get<MoveComponent>(state.edits.front().change).position.x ==
              (decision == Decision::AcceptLocal  ? 1
               : decision == Decision::AcceptPeer ? 3
                                                  : 5));
        CHECK_THROWS(copy.resolve(conflict, decision));
    }
    ReviewSession route("a", "board"), other("b", "board");
    route.edit({"left", AddVia{"a", {10, 10}, 10, 10}});
    route.receive(other.edit({"right", AddVia{"b", {11, 11}, 10, 10}}));
    REQUIRE(route.board().conflicts.size() == 1);
    const auto clearance = route.board().conflicts.front();
    CHECK_THROWS(route.resolve(clearance, Decision::Merge, Edit{"left", AddVia{"a", {9, 9}, 10, 10}}));
    route.resolve(clearance, Decision::AcceptLocal);
    CHECK(route.board().conflicts.empty());
    CHECK(route.board().edits.at(0).entity == "left");
    Scratch tmp;
    const auto repo = tmp.dir / "review.git";
    const auto commit = local.save_git(repo);
    peer.load_git(repo, commit);
    CHECK(peer.replay_bytes() == local.replay_bytes());
    CHECK(peer.threads() == local.threads());
    peer.comment("thread", {-1, 700}, "U1", "OK,\nconfirmed");
    peer.save_git(repo);
    local.load_git(repo);
    CHECK(local.threads() == peer.threads());
    CHECK(local.threads().at("thread").replies.back().peer == "b");
    ReviewSession wrong("x", "other");
    CHECK_THROWS(wrong.load_git(repo));
}

TEST_CASE("Canonical checkpoints survive arbitrary delivery of parent and child edits", "[review]") {
    using namespace collab;
    ReviewSession a("a", "base"), b("b", "base"), c("c", "base");
    const auto root = a.edit({"U1", MoveComponent{{1, 1}}});
    b.receive(root);
    c.receive(root);
    const auto x = b.edit({"U1", MoveComponent{{2, 2}}});
    const auto y = c.edit({"U1", MoveComponent{{9, 9}}});
    a.receive(x);
    a.receive(y);
    const auto last = a.edit({"U1", MoveComponent{{4, 4}}});
    const auto proof = a.replay_bytes();
    std::array<Operation, 4> ops{root, x, y, last};
    std::array<int, 4> order{0, 1, 2, 3};
    do {
        ReviewSession replica("reader", "base");
        for (const auto i : order)
            replica.receive(ops.at(i));
        CHECK(replica.replay_bytes() == proof);
        CHECK(replica.board().sha256 == a.board().sha256);
    } while (std::next_permutation(order.begin(), order.end()));
    ReviewSession pending("reader", "base");
    CHECK(pending.receive(last) == Receipt::Buffered);
    CHECK_THROWS(pending.replay_bytes());
}
} // namespace
