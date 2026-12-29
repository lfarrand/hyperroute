// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/board_input.hpp"
#include "kr/supplier_placement.hpp"
#include "assembly_csv.hpp"
#include "strict_json.hpp"

#include <algorithm>

namespace {

using namespace kr;

constexpr int degree = 1'000'000;
const std::string header = "variant,ref,value,mpn,footprint,x,y,angle,side\r\n";
const std::string diode = "A,D1,LED,L1,Lib:LED,12,4,90,back\r\n";
const std::string resistor = "A,R1,10k,R10,Lib:0402,5,6,0,front\r\n";
const std::string chip = "A,U1,IC,IC2,Lib:QFN,8,7,0,front\r\n";

AssemblyVariantReport variant() {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260101) (generator "test")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
      (variants (variant (name "A")))
      (footprint "Lib:LED" (layer "B.Cu") (at 12 4 90) (uuid "a") (path "/d")
        (property "Reference" "D1") (property "Value" "LED") (property "MPN" "L1")
        (pad "1" smd rect (at -1 0) (size 1 1) (layers "B.Cu") (pinfunction "K")))
      (footprint "Lib:0402" (layer "F.Cu") (at 5 6) (uuid "b") (path "/r")
        (property "Reference" "R1") (property "Value" "10k") (property "MPN" "R10"))
      (footprint "Lib:QFN" (layer "F.Cu") (at 8 7) (uuid "c") (path "/u")
        (property "Reference" "U1") (property "Value" "IC") (property "MPN" "IC1")
        (variant (name "A") (field (name "MPN") (value "IC2")))
        (pad "1" smd rect (at -1 -1) (size 1 1) (layers "F.Cu")))
      (footprint "Lib:0402" (layer "F.Cu") (at 2 3) (uuid "d") (path "/r2")
        (property "Reference" "R2") (property "Value" "10k") (property "MPN" "R10")
        (variant (name "A") (dnp yes)))
    ))");
    AssemblyVariantOptions options;
    options.project_json = "{}";
    options.variant = "A";
    return audit_assembly_variant(pcb, options);
}

std::string change(std::string text, const std::string& from, const std::string& to) {
    const auto index = text.find(from);
    REQUIRE(index != text.npos);
    return text.replace(index, from.size(), to);
}

struct Job {
    AssemblyVariantReport assembly = variant();
    SupplierPlacementOptions opt;

    Job() {
        REQUIRE(assembly.findings.empty());
        REQUIRE(assembly.parts.size() == 4);
        opt.approved = {header + diode + resistor + chip, PlacementFormat::VariantCsv, PlacementFrame{"Fab A"}};
        opt.supplier = opt.approved;
        opt.evidence = PlacementEvidence::Production;
        opt.production_source = "Production list A";
        opt.orientations[assembly.parts[0].object_id] = {PlacementMark::Cathode, 180 * degree, 0, "Pad 1 K"};
        opt.orientations[assembly.parts[1].object_id] = {PlacementMark::Symmetric180, {}, 0, "0402 drawing"};
        opt.orientations[assembly.parts[2].object_id] = {PlacementMark::Pin1, 135 * degree, 0, "IC2 drawing"};
    }

    SupplierPlacementReport run() const { return compare_supplier_placement(assembly, opt); }

    void approve_diode() {
        const auto review = run().reviews.at(0);
        opt.approvals.push_back({review.binding, review.dx_nm.value(), review.dy_nm.value(),
                                 "A. Reviewer", "Pickup drawing, \"B\"\nline 3"});
    }
};

bool has(const SupplierPlacementReport& report, const std::string& ref, const std::string& issue) {
    for (const auto& part : report.reviews)
        if (part.reference == ref)
            for (const auto& finding : part.findings)
                if (finding.starts_with(issue)) return true;
    return false;
}

}  // namespace

TEST_CASE("Supplier placement compares the selected fitted variant in reference order", "[supplier-placement]") {
    Job job;
    job.opt.supplier.bytes = header + chip + resistor + diode;
    const auto report = job.run();
    REQUIRE(report.status == "pass");
    REQUIRE(report.reviews.size() == 4);
    const auto& d = report.reviews[0];
    CHECK(d.reference == "D1");
    CHECK(d.binding.object_id == job.assembly.parts[0].object_id);
    CHECK(d.binding.approved_sha256 == input_sha256(job.opt.approved.bytes));
    CHECK(d.binding.supplier_sha256 == input_sha256(job.opt.supplier.bytes));
    CHECK(d.sign_off == "pending");
    CHECK(d.approved_row == 2);
    CHECK(d.supplier_row == 4);
    CHECK(d.dx_nm == 0);
    CHECK(d.dy_nm == 0);
    CHECK(d.approved_direction_udeg == 270 * degree);
    CHECK(d.supplier_direction_udeg == 270 * degree);
    CHECK(report.reviews[2].sign_off == "excluded");
}

TEST_CASE("Supplier placement checks both axes at the inclusive limit", "[supplier-placement]") {
    Job job;
    job.opt.axis_tolerance_nm = 10'000;
    job.opt.supplier.bytes = change(job.opt.approved.bytes, "12,4", "12.01,3.99");
    const auto edge = job.run();
    REQUIRE(edge.status == "pass");
    CHECK(edge.reviews[0].dx_nm == 10'000);
    CHECK(edge.reviews[0].dy_nm == -10'000);
    for (const auto* xy : {"12.010001,4", "12,3.989999"}) {
        job.opt.supplier.bytes = change(job.opt.approved.bytes, "12,4", xy);
        CHECK(has(job.run(), "D1", "offset"));
    }
}

TEST_CASE("Equal centroids cannot clear a rotated cathode or pin 1", "[supplier-placement]") {
    Job job;
    for (const int rotation : {90, 180}) {
        const auto d = change(diode, "90,back", std::to_string(90 + rotation) + ",back");
        const auto r = change(resistor, "0,front", std::to_string(rotation) + ",front");
        const auto u = change(chip, "0,front", std::to_string(rotation) + ",front");
        job.opt.supplier.bytes = header + d + r + u;
        job.opt.approvals.clear();
        job.approve_diode();
        const auto report = job.run();
        REQUIRE(report.status == "fail");
        CHECK(has(report, "D1", "polarity"));
        CHECK(has(report, "U1", "polarity"));
        CHECK(has(report, "R1", "rotation") == (rotation == 90));
        CHECK(report.reviews[0].dx_nm == 0);
        CHECK(report.reviews[0].sign_off == "blocked");
        CHECK(report.reviews[0].supplier_direction_udeg == (rotation - 90) * degree);
        CHECK(report.reviews[3].supplier_direction_udeg == (135 + rotation) * degree);
    }
    job.opt.approvals.clear();
    job.opt.rotation_tolerance_udeg = degree;
    job.opt.supplier.bytes = header + change(diode, "90,back", "-270,back") +
        change(resistor, "0,front", "181,front") + change(chip, "0,front", "359,front");
    CHECK(job.run().status == "pass");
    job.opt.rotation_tolerance_udeg--;
    CHECK(has(job.run(), "U1", "polarity"));
    CHECK(has(job.run(), "R1", "rotation"));
}

TEST_CASE("Supplier frames separate bottom X reflection from rotation sense and package zero", "[supplier-placement]") {
    Job job;
    job.opt.supplier = {"Ref,Val,Package,PosX,PosY,Rot,Side\nD1,LED,LED,-11,-2,-60,bottom\n"
                        "R1,10k,0402,4,-4,0,top\nU1,IC,QFN,7,-5,0,top\n",
                        PlacementFormat::KiCadCsv, PlacementFrame{"Drill", 1'000'000, 2'000'000,
                                                                false, true, true, false, true}};
    job.opt.orientations.at(job.assembly.parts[0].object_id).supplier_zero_udeg = 30 * degree;
    const auto normalized = job.run();
    REQUIRE(normalized.status == "pass");
    CHECK(normalized.reviews[0].frame_delta_udeg == -30 * degree);
    CHECK(normalized.reviews[0].supplier_zero_udeg == 30 * degree);
    CHECK(normalized.reviews[0].rotation_delta_udeg == 0);
    job.opt.supplier.frame->negate_bottom_x = false;
    const auto mirrored = job.run();
    CHECK(has(mirrored, "D1", "offset"));
    CHECK(mirrored.reviews[0].dx_nm == -22'000'000);
    job.opt.supplier.frame->bottom_clockwise = false;
    CHECK(has(job.run(), "D1", "polarity"));
    job.opt.supplier.bytes = change(job.opt.supplier.bytes, "bottom", "top");
    CHECK(has(job.run(), "D1", "supplier.side"));
}

TEST_CASE("Supplier placement accepts declared KiCad position units and local transcriptions", "[supplier-placement]") {
    Job job;
    job.opt.supplier = {R"(### Footprint positions
## Unit = inches, Angle = deg.
## Side : All
# Ref     Val       Package                PosX       PosY       Rot  Side
D1        LED       LED                 0.4724    -0.1575   90.0000  bottom
R1        10k       0402                0.1969    -0.2362    0.0000  top
U1        IC        QFN                 0.3150    -0.2756    0.0000  top
## End
)", PlacementFormat::KiCadPos, PlacementFrame{"Board", 0, 0, true, true}};
    job.opt.axis_tolerance_nm = 1270;
    CHECK(job.run().status == "pass");
    job.opt.supplier.frame->inches = false;
    CHECK(job.run().status == "unknown");
    job.opt.supplier = {R"([
      {"ref":"D1","value":"LED","footprint":"LED","x":12,"y":4,"angle":90,"side":"back","dnp":false},
      {"ref":"R1","value":"10k","footprint":"0402","x":5,"y":6,"angle":0,"side":"front"},
      {"variant":"A","ref":"U1","value":"IC","mpn":"IC2","footprint":"QFN","x":8,"y":7,"angle":0,"side":"front"}
    ])", PlacementFormat::Json, PlacementFrame{"Board"}};
    job.opt.evidence = PlacementEvidence::Transcription;
    CHECK(job.run().status == "unknown");
    job.opt.transcribed_by = "Assembler";
    CHECK(job.run().status == "pass");
    job.opt.supplier.bytes = change(job.opt.supplier.bytes, "false", "true");
    CHECK(has(job.run(), "D1", "supplier.unfitted"));
}

TEST_CASE("A pickup approval binds both original files, the part and its review context", "[supplier-placement]") {
    Job job;
    job.opt.supplier.bytes = change(job.opt.approved.bytes, "12,4", "12.2,3.75");
    REQUIRE(has(job.run(), "D1", "offset"));
    job.approve_diode();
    const auto accepted = job.run();
    REQUIRE(accepted.status == "pass");
    CHECK(accepted.reviews[0].sign_off == "approved");
    CHECK(accepted.reviews[0].reviewer == "A. Reviewer");
    CHECK(accepted.reviews[0].reason == job.opt.approvals[0].reason);
    CHECK(accepted.reviews[0].dx_nm == 200'000);
    CHECK(accepted.reviews[0].dy_nm == -250'000);
    SECTION("an edit to a different supplier row invalidates the approval") {
        job.opt.supplier.bytes = change(job.opt.supplier.bytes, "8,7", "8.0,7");
    }
    SECTION("an edit to the approved file invalidates the approval") { job.opt.approved.bytes += "\n"; }
    SECTION("the approval cannot move to a different part") {
        job.opt.approvals[0].binding.object_id = job.assembly.parts[1].object_id;
        CHECK(has(job.run(), "R1", "stale_approval"));
    }
    SECTION("an approval cannot outlive the assembly object") {
        job.opt.approvals[0].binding.object_id = "gone";
        CHECK(has(job.run(), "", "orphaned_approval"));
    }
    SECTION("the frame source changes") { job.opt.supplier.frame->source += " revised"; }
    SECTION("the part evidence changes") {
        job.opt.orientations.at(job.assembly.parts[0].object_id).source += " revised";
    }
    SECTION("the assembly revision changes") { job.assembly.revision += "2"; }
    SECTION("the signed offset must match") { job.opt.approvals[0].dy_nm++; }
    SECTION("a blank reviewer cannot grant approval") {
        job.opt.approvals[0].reviewer = " ";
        CHECK(has(job.run(), "D1", "incomplete_approval"));
    }
    SECTION("a duplicate approval blocks sign-off") {
        job.opt.approvals.push_back(job.opt.approvals.front());
        CHECK(has(job.run(), "D1", "duplicate_approval"));
    }
    const auto stale = job.run();
    REQUIRE(stale.status == "fail");
    CHECK(has(stale, "D1", "offset"));
    CHECK(stale.reviews[0].sign_off == "blocked");
}

TEST_CASE("A missing package zero and an explicit zero have different review bindings", "[supplier-placement]") {
    Job job;
    auto& o = job.opt.orientations.at(job.assembly.parts[0].object_id);
    o.supplier_zero_udeg.reset();
    job.opt.supplier.bytes = change(job.opt.supplier.bytes, "90,back", "180,back");
    const auto unknown = job.run();
    REQUIRE(unknown.status == "unknown");
    CHECK(unknown.reviews.at(0).frame_delta_udeg == 90 * degree);
    CHECK_FALSE(unknown.reviews.at(0).rotation_delta_udeg);
    job.approve_diode();
    o.supplier_zero_udeg = 0;
    const auto report = job.run();
    CHECK(has(report, "D1", "stale_approval"));
    CHECK(has(report, "D1", "polarity"));
}

TEST_CASE("Supplier placement identifies wrong fit, identity and file membership", "[supplier-placement]") {
    Job job;
    job.opt.supplier.bytes = header + change(resistor, "R1", "R2") + change(chip, "U1", "X1")
        + "B,U1,wrong,IC1,Lib:Other,8,7,0,back\n" + diode + diode;
    job.opt.approved.bytes = header + resistor + resistor + chip + change(chip, "U1", "X2");
    const auto report = job.run();
    CHECK(report.status == "fail");
    CHECK(has(report, "D1", "supplier.duplicate"));
    CHECK(has(report, "D1", "approved.missing"));
    CHECK(has(report, "R1", "supplier.missing"));
    CHECK(has(report, "R1", "approved.duplicate"));
    CHECK(has(report, "R2", "supplier.dnp"));
    CHECK(has(report, "X1", "supplier.extra"));
    CHECK(has(report, "X2", "approved.extra"));
    for (const auto* name : {"mpn", "value", "side", "variant", "package"})
        CHECK(has(report, "U1", std::string("supplier.") + name));
    job.assembly.parts[0].in_position_file = false;
    CHECK(has(job.run(), "D1", "supplier.excluded"));
    job.opt.supplier.bytes = "variant,ref,value,mpn,footprint,x,y,angle,side,dnp\n"
                             "A,U1,IC,IC2,QFN,8,7,0,front,true\n";
    CHECK(has(job.run(), "U1", "supplier.unfitted"));
    job.opt.approved.bytes += change(resistor, "R1", "R2");
    CHECK(has(job.run(), "R2", "approved.dnp"));
}

TEST_CASE("Missing polarity, origin or production evidence cannot pass", "[supplier-placement]") {
    Job job;
    auto& o = job.opt.orientations.at(job.assembly.parts[0].object_id);
    SECTION("a pin label without a direction") { o.direction_udeg.reset(); }
    SECTION("a direction without a source") { o.source.clear(); }
    SECTION("an unknown package zero") { o.supplier_zero_udeg.reset(); }
    SECTION("no package evidence") { job.opt.orientations.clear(); }
    SECTION("an unknown approved frame") { job.opt.approved.frame.reset(); }
    SECTION("an unknown origin") { job.opt.supplier.frame.reset(); }
    SECTION("an undocumented frame") { job.opt.supplier.frame->source.clear(); }
    SECTION("an out of range origin") { job.opt.supplier.frame->origin_x_nm = INT64_MAX; }
    SECTION("an exact preview with an approval") {
        job.approve_diode();
        job.opt.evidence = PlacementEvidence::Preview;
    }
    SECTION("a preview transcription has no production source") {
        job.opt.evidence = PlacementEvidence::Transcription;
        job.opt.transcribed_by = "Reviewer";
        job.opt.production_source.clear();
    }
    SECTION("an unknown source") { job.opt.evidence = PlacementEvidence::Unknown; }
    SECTION("the tolerance cannot mask a quarter turn") { job.opt.rotation_tolerance_udeg = 90 * degree; }
    SECTION("a negative distance tolerance") { job.opt.axis_tolerance_nm = -1; }
    SECTION("an ambiguous variant reference") { job.assembly.parts.push_back(job.assembly.parts[0]); }
    SECTION("an unverified assembly") {
        job.assembly.findings.push_back({AssemblyIssue::Unassessed, "", "D1", "Ambiguous UUID"});
    }
    SECTION("an empty variant") { job.assembly.parts.clear(); }
    SECTION("an unknown board layer") { job.assembly.parts[0].layer.clear(); }
    const auto report = job.run();
    REQUIRE(report.status == "unknown");
    CHECK(report.reviews.at(0).sign_off == "blocked");
}

TEST_CASE("Malformed production lists never produce a partial pass", "[supplier-placement]") {
    Job job;
    for (const auto& text : {std::string{}, header + "D1\n", header + "\"D1", header + change(diode, "12", "nan"),
                             header + change(diode, "12", "12x"), header + change(diode, "back", "B")}) {
        job.opt.supplier.bytes = text;
        CHECK(job.run().status == "unknown");
    }
    job.opt.supplier.format = PlacementFormat::Json;
    for (auto text : {"[] extra", "{}", "[{}]", "[{\"ref\":1}]", "[{\"ref\":1,\"ref\":2}]",
                      R"([{"ref":"D1","value":"LED","footprint":"LED","x":12,"y":4,"angle":90,"side":"back","DNP":true}])"}) {
        job.opt.supplier.bytes = text;
        CHECK(job.run().status == "unknown");
    }
    job.opt.supplier = {"## Unit = mm, Angle = deg.\n# Ref Val Package PosX PosY Rot Side\n",
                        PlacementFormat::KiCadPos, PlacementFrame{"Board"}};
    CHECK(job.run().status == "unknown");
    job.opt.supplier.bytes += "## End\nD1 LED LED 12 4 90 bottom\n";
    CHECK(job.run().status == "unknown");
}

TEST_CASE("Supplier review JSON and CSV retain the signed evidence byte for byte", "[supplier-placement][golden]") {
    Job job;
    job.opt.supplier.bytes = header + change(diode, "12,4", "12.2,3.75") + resistor + chip;
    job.approve_diode();
    const auto report = job.run();
    const auto json = format_supplier_placement_json(report);
    const auto csv = format_supplier_placement_csv(report);
    CHECK(json == format_supplier_placement_json(job.run()));
    CHECK(csv == format_supplier_placement_csv(job.run()));
    detail::JsonValue parsed;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(parsed, error));
    const auto& rows = parsed.obj_val.at("reviews").arr_val;
    REQUIRE(rows.size() == 4);
    CHECK(rows[0].obj_val.at("dx_nm").int_val == 200'000);
    CHECK(rows[0].obj_val.at("reason").str_val == job.opt.approvals[0].reason);
    const auto table = detail::read_csv(csv, "review");
    REQUIRE(table.size() == 5);
    CHECK(table[1].size() == table[0].size());
    CHECK(table[1].at(table[0].size() - 2) == job.opt.approvals[0].reason);
    CHECK(input_sha256(json) == "dfb4c00de02f860a4c2969faf41f2adea8c8bee80c989b8850ab68436e32db8b");
    CHECK(input_sha256(csv) == "281fb1f5075fb2a0863154927bfdf6f4966c4d97c2bb910e52971c8893648f8d");
    job.opt.supplier.bytes = change(job.opt.supplier.bytes, "IC2", "\"wrong,part\"");
    const auto failed = job.run();
    CHECK(has(failed, "U1", "supplier.mpn"));
    CHECK(detail::StrictJsonParser(format_supplier_placement_json(failed)).parse(parsed, error));
    CHECK(detail::read_csv(format_supplier_placement_csv(failed), "review").back().back().find("wrong,part")
          != std::string::npos);
}
