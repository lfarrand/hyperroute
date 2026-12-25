// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <string>
#include <vector>

// Include every public header in include/kr/*.hpp to verify zero ODR / symbol collisions.
#include "kr/board.hpp"
#include "kr/cli.hpp"
#include "kr/current_sizing.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/diff_pair_router.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/length_match.hpp"
#include "kr/part_data.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/power_planes.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/sexpr.hpp"
#include "kr/thermal_dc.hpp"
#include "kr/via_spans.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

PartThermalElectricalRecord make_sample_buck_record() {
    PartThermalElectricalRecord rec;
    rec.key.mpn = "TPS54302DDCR";
    rec.key.manufacturer = "Texas Instruments";
    rec.key.value = "TPS54302";
    rec.key.footprint_name = "Package_TO_SOT_SMD:SOT-23-6";
    rec.key.package_hint = "SOT-23-6";
    rec.role = PartRole::SwitchingRegulator;

    rec.provenance.provider = "pcbparts.dev";
    rec.provenance.source_url = "https://www.ti.com/lit/ds/symlink/tps54302.pdf";
    rec.provenance.datasheet_ref = "TI SLVSD21C Section 6.5 p.6";
    rec.provenance.excerpt = "3-A continuous output current, 4.5-V to 28-V input";
    rec.provenance.fetched_utc = "2026-12-15T12:00:00Z";
    rec.provenance.reviewed_by_manufacturer = true;
    rec.provenance.read_method = "structured_field";
    rec.provenance.schema_version = 1;

    rec.max_current_a = {3.0, PartValueQualification::ExactMax, "continuous", "A"};
    rec.v_in_min_v = {4.5, PartValueQualification::MinGuaranteed, "operating", "V"};
    rec.v_in_max_v = {28.0, PartValueQualification::ExactMax, "operating", "V"};
    rec.v_ref_v = {0.596, PartValueQualification::Nominal, "25C", "V"};
    rec.efficiency_typical = {0.92, PartValueQualification::TypicalOnly, "12V->5V 1A", "ratio"};
    rec.quiescent_current_a = {45e-6, PartValueQualification::TypicalOnly, "no load", "A"};
    rec.rds_on_max_ohm = {0.085, PartValueQualification::ExactMax, "HS FET 25C", "ohm"};
    rec.t_j_max_c = {150.0, PartValueQualification::ExactMax, "abs max", "C"};
    rec.theta_ja_c_per_w = {127.0, PartValueQualification::Nominal, "JEDEC high-K", "C/W"};
    rec.theta_jc_c_per_w = {42.0, PartValueQualification::Nominal, "top", "C/W"};
    rec.theta_jb_c_per_w = {25.0, PartValueQualification::Nominal, "board", "C/W"};
    rec.derating_curve = {{25.0, 1.0}, {85.0, 1.0}, {125.0, 0.5}, {150.0, 0.0}};
    rec.pin_roles = {{"1", "GND"}, {"2", "SW"}, {"3", "VIN"}, {"4", "FB"}, {"5", "EN"}, {"6", "BOOT"}};
    return rec;
}

class MockProvider final : public PartLookupProvider {
public:
    explicit MockProvider(std::string pname) : name_(std::move(pname)) {}

    std::string name() const override { return name_; }

    void set_response(const PartQueryKey& key, PartLookupOutcome out) {
        responses_[canonical_part_key(key)] = std::move(out);
    }

    PartLookupOutcome lookup(const PartQueryKey& key) override {
        ++calls;
        const std::string ckey = canonical_part_key(key);
        const auto it = responses_.find(ckey);
        if (it != responses_.end()) return it->second;
        return default_outcome;
    }

    int calls = 0;
    PartLookupOutcome default_outcome{PartLookupStatus::NotFound, std::nullopt, false, ""};

private:
    std::string name_;
    std::map<std::string, PartLookupOutcome> responses_;
};

std::filesystem::path make_temp_dir(const std::string& tag) {
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / ("kr_part_data_test_" + tag);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

}  // namespace

TEST_CASE("part_data: enum conversions and canonical key hashing", "[part_data]") {
    const PartValueQualification quals[] = {
        PartValueQualification::ExactMax,
        PartValueQualification::TypicalOnly,
        PartValueQualification::MinGuaranteed,
        PartValueQualification::Nominal,
        PartValueQualification::InferredFallback,
        PartValueQualification::Unknown,
    };
    for (auto q : quals) {
        const auto parsed = parse_part_value_qualification(part_value_qualification_name(q));
        REQUIRE(parsed.has_value());
        CHECK(*parsed == q);
    }
    CHECK_FALSE(parse_part_value_qualification("bogus").has_value());

    const PartRole roles[] = {
        PartRole::Unknown, PartRole::Resistor, PartRole::Capacitor, PartRole::Inductor,
        PartRole::FerriteBead, PartRole::Fuse, PartRole::Diode, PartRole::Mosfet,
        PartRole::Bjt, PartRole::LdoRegulator, PartRole::SwitchingRegulator,
        PartRole::Microcontroller, PartRole::Fpga, PartRole::Connector,
        PartRole::Led, PartRole::Crystal, PartRole::IcOther,
    };
    for (auto r : roles) {
        const auto parsed = parse_part_role(part_role_name(r));
        REQUIRE(parsed.has_value());
        CHECK(*parsed == r);
    }
    CHECK_FALSE(parse_part_role("transmogrifier").has_value());
    CHECK(std::string(part_lookup_status_name(PartLookupStatus::Found)) == "found");
    CHECK(std::string(part_lookup_status_name(PartLookupStatus::NotFound)) == "not_found");
    CHECK(std::string(part_lookup_status_name(PartLookupStatus::ProviderUnavailable)) == "provider_unavailable");
    CHECK(std::string(part_lookup_status_name(PartLookupStatus::BudgetExceeded)) == "budget_exceeded");
    CHECK(std::string(part_lookup_status_name(PartLookupStatus::InvalidResponse)) == "invalid_response");

    PartQueryKey a;
    a.mpn = "  tps54302ddcr ";
    a.manufacturer = "Texas\t\nInstruments";
    a.value = "TPS54302";
    a.footprint_name = "Package_TO_SOT_SMD:SOT-23-6";
    a.package_hint = "sot-23-6";

    PartQueryKey b;
    b.mpn = "TPS54302DDCR";
    b.manufacturer = "TEXAS INSTRUMENTS";
    b.value = "tps54302";
    b.footprint_name = "PACKAGE_TO_SOT_SMD:SOT-23-6";
    b.package_hint = "SOT-23-6";

    CHECK(canonical_part_key(a) == canonical_part_key(b));
    CHECK(canonical_part_hash(a) == canonical_part_hash(b));
    CHECK(canonical_part_hash(a) == "cf6a855f6ee29d1b9183ff7820777cd736f7f130d0a2c82e4639cc7dd9bbf52f");
    CHECK(canonical_part_hash(a).size() == 64);

    // Pipe characters inside tokens are escaped to '/' so fields never collide.
    PartQueryKey pipe_k;
    pipe_k.mpn = "A|B";
    CHECK(canonical_part_key(pipe_k).find("mpn=A/B|") == 0);
}

TEST_CASE("part_data: passive value parser handles EE notations", "[part_data]") {
    auto r1 = parse_passive_value("10k");
    REQUIRE(r1.has_value());
    CHECK(r1->role == PartRole::Resistor);
    CHECK(r1->qualification == PartValueQualification::Nominal);
    REQUIRE(r1->resistance_ohm.has_value());
    CHECK(*r1->resistance_ohm == Approx(10000.0));

    auto r2 = parse_passive_value("4k7");
    REQUIRE(r2.has_value());
    CHECK(*r2->resistance_ohm == Approx(4700.0));

    auto r3 = parse_passive_value("0R05");
    REQUIRE(r3.has_value());
    CHECK(*r3->resistance_ohm == Approx(0.05));

    auto r4 = parse_passive_value("R05");
    REQUIRE(r4.has_value());
    CHECK(*r4->resistance_ohm == Approx(0.05));

    auto r5 = parse_passive_value("100mR");
    REQUIRE(r5.has_value());
    CHECK(*r5->resistance_ohm == Approx(0.1));

    auto r6 = parse_passive_value("330\xCE\xA9");  // 330Ω
    REQUIRE(r6.has_value());
    CHECK(*r6->resistance_ohm == Approx(330.0));

    auto r7 = parse_passive_value("1M2");
    REQUIRE(r7.has_value());
    CHECK(*r7->resistance_ohm == Approx(1.2e6));

    auto r8 = parse_passive_value("470", "R12");
    REQUIRE(r8.has_value());
    CHECK(*r8->resistance_ohm == Approx(470.0));
    CHECK_FALSE(parse_passive_value("470", "U1").has_value());

    auto c1 = parse_passive_value("4.7uF 16V X7R");
    REQUIRE(c1.has_value());
    CHECK(c1->role == PartRole::Capacitor);
    REQUIRE(c1->capacitance_f.has_value());
    CHECK(*c1->capacitance_f == Approx(4.7e-6));

    auto c2 = parse_passive_value("100n");
    REQUIRE(c2.has_value());
    CHECK(c2->role == PartRole::Capacitor);
    CHECK(*c2->capacitance_f == Approx(100e-9));

    auto c3 = parse_passive_value("10\xC2\xB5""F");  // 10µF
    REQUIRE(c3.has_value());
    CHECK(*c3->capacitance_f == Approx(10e-6));

    auto c4 = parse_passive_value("22p");
    REQUIRE(c4.has_value());
    CHECK(*c4->capacitance_f == Approx(22e-12));

    auto c5 = parse_passive_value("4u7", "C5");
    REQUIRE(c5.has_value());
    CHECK(c5->role == PartRole::Capacitor);
    CHECK(*c5->capacitance_f == Approx(4.7e-6));

    auto l1 = parse_passive_value("2.2uH");
    REQUIRE(l1.has_value());
    CHECK(l1->role == PartRole::Inductor);
    REQUIRE(l1->inductance_h.has_value());
    CHECK(*l1->inductance_h == Approx(2.2e-6));

    auto l2 = parse_passive_value("2u2", "L1");
    REQUIRE(l2.has_value());
    CHECK(l2->role == PartRole::Inductor);
    CHECK(*l2->inductance_h == Approx(2.2e-6));

    auto l3 = parse_passive_value("470nH");
    REQUIRE(l3.has_value());
    CHECK(*l3->inductance_h == Approx(470e-9));

    auto l4 = parse_passive_value("1mH");
    REQUIRE(l4.has_value());
    CHECK(*l4->inductance_h == Approx(1e-3));

    CHECK_FALSE(parse_passive_value("").has_value());
    CHECK_FALSE(parse_passive_value("STM32F405").has_value());
    CHECK_FALSE(parse_passive_value("DNP").has_value());
    CHECK_FALSE(parse_passive_value("10xyz").has_value());
    CHECK_FALSE(parse_passive_value("R05x").has_value());
}

TEST_CASE("part_data: extract_board_part_queries from KiCadPcb", "[part_data]") {
    const std::string pcb_text = R"kicad(
(kicad_pcb (version 20240108) (generator "pcbnew")
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
  )
  (footprint "Resistor_SMD:R_0603_1608Metric"
    (layer "F.Cu")
    (at 10 10)
    (property "Reference" "R2")
    (property "Value" "10k")
    (property "MPN" "RC0603FR-0710KL")
    (property "Manufacturer" "Yageo")
    (property "LCSC" "C25804")
  )
  (footprint "Resistor_SMD:R_0603_1608Metric"
    (layer "F.Cu")
    (at 15 10)
    (property "Reference" "R1")
    (property "Value" "10k")
    (property "MPN" "RC0603FR-0710KL")
    (property "Manufacturer" "Yageo")
    (property "DigiKey" "311-10.0KHRCT-ND")
  )
  (footprint "Capacitor_SMD:C_0402_1005Metric"
    (layer "F.Cu")
    (at 20 10)
    (property "Reference" "C1")
    (property "Value" "100nF")
  )
  (footprint "Inductor_SMD:L_Bourns_SRP4020TA"
    (layer "F.Cu")
    (at 25 10)
    (property "Reference" "L1")
    (property "Value" "2.2uH")
    (property "Mouser" "652-SRP4020TA-2R2M")
    (property "Datasheet" "https://bourns.com/docs/srp4020ta.pdf")
  )
  (footprint "Package_TO_SOT_SMD:SOT-23-6"
    (layer "F.Cu")
    (at 30 10)
    (property "Reference" "U1")
    (property "Value" "TPS54302")
    (property "MPN" "TPS54302DDCR")
  )
  (footprint "Package_QFP:LQFP-64_10x10mm_P0.5mm"
    (layer "F.Cu")
    (at 45 10)
    (property "Reference" "U2")
    (property "Value" "STM32F405RGT6")
  )
  (footprint "Package_TO_SOT_SMD:SOT-23"
    (layer "F.Cu")
    (at 55 10)
    (property "Reference" "Q1")
    (property "Value" "2N7002")
  )
  (footprint "LED_SMD:LED_0603_1608Metric"
    (layer "F.Cu")
    (at 60 10)
    (property "Reference" "D1")
    (property "Value" "LED_Green")
  )
)
)kicad";

    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    const std::vector<PartQueryKey> queries = extract_board_part_queries(pcb);
    // R1 and R2 deduplicate into a single query, leaving 7 unique parts sorted deterministically.
    REQUIRE(queries.size() == 7);

    // Verify deterministic sort order by canonical_part_key.
    for (std::size_t i = 1; i < queries.size(); ++i) {
        CHECK(canonical_part_key(queries[i - 1]) < canonical_part_key(queries[i]));
    }

    const PartQueryKey* r_key = nullptr;
    const PartQueryKey* c_key = nullptr;
    const PartQueryKey* l_key = nullptr;
    const PartQueryKey* u1_key = nullptr;
    const PartQueryKey* u2_key = nullptr;
    const PartQueryKey* d1_key = nullptr;
    for (const auto& q : queries) {
        if (q.mpn == "RC0603FR-0710KL") r_key = &q;
        if (q.value == "100nF") c_key = &q;
        if (q.value == "2.2uH") l_key = &q;
        if (q.mpn == "TPS54302DDCR") u1_key = &q;
        if (q.value == "STM32F405RGT6") u2_key = &q;
        if (q.value == "LED_Green") d1_key = &q;
    }

    REQUIRE(r_key != nullptr);
    CHECK(r_key->references == std::vector<std::string>{"R1", "R2"});
    CHECK(r_key->package_hint == "0603");
    CHECK(r_key->lcsc_pn == "C25804");
    CHECK(r_key->digikey_pn == "311-10.0KHRCT-ND");
    REQUIRE(r_key->nominal_resistance_ohm.has_value());
    CHECK(*r_key->nominal_resistance_ohm == Approx(10000.0));
    CHECK(r_key->inferred_role == PartRole::Resistor);

    REQUIRE(c_key != nullptr);
    CHECK(c_key->package_hint == "0402");
    REQUIRE(c_key->nominal_capacitance_f.has_value());
    CHECK(*c_key->nominal_capacitance_f == Approx(100e-9));

    REQUIRE(l_key != nullptr);
    CHECK(l_key->mouser_pn == "652-SRP4020TA-2R2M");
    CHECK(l_key->datasheet_url == "https://bourns.com/docs/srp4020ta.pdf");
    REQUIRE(l_key->nominal_inductance_h.has_value());
    CHECK(*l_key->nominal_inductance_h == Approx(2.2e-6));

    REQUIRE(u1_key != nullptr);
    CHECK(u1_key->package_hint == "SOT-23-6");
    CHECK(u1_key->inferred_role == PartRole::SwitchingRegulator);

    REQUIRE(u2_key != nullptr);
    CHECK(u2_key->package_hint == "LQFP-64");
    CHECK(u2_key->inferred_role == PartRole::Microcontroller);

    REQUIRE(d1_key != nullptr);
    CHECK(d1_key->inferred_role == PartRole::Led);
}

TEST_CASE("part_data: strict record validation and derating interpolation", "[part_data]") {
    PartThermalElectricalRecord rec = make_sample_buck_record();
    std::vector<std::string> errs;
    REQUIRE(validate_part_record(rec, &errs));
    CHECK(errs.empty());

    // Missing optional fields must remain std::nullopt (never 0.0).
    CHECK_FALSE(rec.saturation_current_a.has_value());
    CHECK_FALSE(rec.dropout_v.has_value());
    CHECK_FALSE(rec.max_power_w.has_value());
    CHECK(rec.has_typical_warning());

    // Derating curve piecewise linear interpolation and endpoint clamping.
    REQUIRE(rec.derated_limit_at(0.0).has_value());
    CHECK(*rec.derated_limit_at(0.0) == Approx(1.0));
    CHECK(*rec.derated_limit_at(85.0) == Approx(1.0));
    CHECK(*rec.derated_limit_at(105.0) == Approx(0.75));
    CHECK(*rec.derated_limit_at(125.0) == Approx(0.5));
    CHECK(*rec.derated_limit_at(137.5) == Approx(0.25));
    CHECK(*rec.derated_limit_at(175.0) == Approx(0.0));
    CHECK_FALSE(rec.derated_limit_at(std::numeric_limits<double>::quiet_NaN()).has_value());

    REQUIRE(rec.derated_current_limit_a(105.0).has_value());
    CHECK(*rec.derated_current_limit_a(105.0) == Approx(2.25));
    CHECK_FALSE(rec.derated_power_limit_w(105.0).has_value());

    // TypicalOnly cannot populate a maximum field (rds_on_max_ohm / max_current_a).
    {
        auto bad = rec;
        bad.rds_on_max_ohm = {0.060, PartValueQualification::TypicalOnly, "typ", "ohm"};
        errs.clear();
        CHECK_FALSE(validate_part_record(bad, &errs));
        REQUIRE(!errs.empty());
        CHECK_THAT(errs.front(), ContainsSubstring("typical_only"));
    }

    // Negative impedance rejected.
    {
        auto bad = rec;
        bad.dc_resistance_ohm = {-0.01, PartValueQualification::Nominal, "", "ohm"};
        errs.clear();
        CHECK_FALSE(validate_part_record(bad, &errs));
        CHECK_THAT(errs.front(), ContainsSubstring("negative"));
    }

    // Out-of-range efficiency rejected.
    {
        auto bad = rec;
        bad.efficiency_typical = {1.15, PartValueQualification::TypicalOnly, "", "ratio"};
        errs.clear();
        CHECK_FALSE(validate_part_record(bad, &errs));
        CHECK_THAT(errs.front(), ContainsSubstring("[0,1]"));
    }

    // NaN / Inf rejected.
    {
        auto bad = rec;
        bad.theta_ja_c_per_w = {std::numeric_limits<double>::infinity(), PartValueQualification::Nominal, "", "C/W"};
        errs.clear();
        CHECK_FALSE(validate_part_record(bad, &errs));
        CHECK_THAT(errs.front(), ContainsSubstring("non-finite"));
    }

    // v_in_min_v > v_in_max_v rejected.
    {
        auto bad = rec;
        bad.v_in_min_v = {30.0, PartValueQualification::MinGuaranteed, "", "V"};
        bad.v_in_max_v = {12.0, PartValueQualification::ExactMax, "", "V"};
        errs.clear();
        CHECK_FALSE(validate_part_record(bad, &errs));
        CHECK_THAT(errs.front(), ContainsSubstring("v_in_min_v"));
    }

    // Non-monotonic or out-of-range derating curve rejected.
    {
        auto bad = rec;
        bad.derating_curve = {{25.0, 1.0}, {85.0, 0.5}, {125.0, 0.8}};
        errs.clear();
        CHECK_FALSE(validate_part_record(bad, &errs));
        CHECK_FALSE(bad.derated_limit_at(50.0).has_value());
    }
    {
        auto bad = rec;
        bad.derating_curve = {{25.0, 1.0}, {25.0, 0.8}};
        errs.clear();
        CHECK_FALSE(validate_part_record(bad, &errs));
    }
    {
        auto bad = rec;
        bad.derating_curve = {{25.0, 1.2}, {100.0, 0.0}};
        errs.clear();
        CHECK_FALSE(validate_part_record(bad, &errs));
    }

    // Uncited datasheet_answer rejected.
    {
        auto bad = rec;
        bad.provenance.read_method = "datasheet_answer";
        bad.provenance.datasheet_ref.clear();
        bad.provenance.source_url.clear();
        errs.clear();
        CHECK_FALSE(validate_part_record(bad, &errs));
        CHECK_THAT(errs.front(), ContainsSubstring("citation"));
    }

    // Unsupported schema_version rejected.
    {
        auto bad = rec;
        bad.provenance.schema_version = 2;
        errs.clear();
        CHECK_FALSE(validate_part_record(bad, &errs));
    }
}

TEST_CASE("part_data: canonical JSON cache round-trip, atomic save, and strict rejections",
          "[part_data]") {
    PartDataCache cache;
    PartThermalElectricalRecord rec = make_sample_buck_record();
    rec.provenance.excerpt = "Quote \"3A\" line1\nline2\\path\t\xC2\xB5""A";
    PartProvenance sec;
    sec.provider = "zenode.ai";
    sec.datasheet_ref = "TI SLVSD21C p.12";
    sec.read_method = "datasheet_answer";
    sec.fetched_utc = "2026-12-15T12:01:00Z";
    rec.secondary_provenances.push_back(sec);

    std::string err;
    REQUIRE(cache.put(rec, false, &err));
    CHECK(cache.size() == 1);
    CHECK(cache.contains(rec.key));

    // Default fallback record must NEVER be cached.
    PartQueryKey rkey;
    rkey.value = "10k";
    rkey.nominal_resistance_ohm = 10000.0;
    rkey.inferred_role = PartRole::Resistor;
    const auto fallback_rec = make_nominal_fallback_record(rkey);
    CHECK(fallback_rec.provenance.read_method == "default");
    CHECK_FALSE(cache.put(fallback_rec, false, &err));
    CHECK(cache.stats().rejected_entries == 1);

    // User-corrected record protection.
    auto user_rec = rec;
    user_rec.provenance.user_corrected = true;
    user_rec.max_current_a.value = 2.5;
    REQUIRE(cache.put(user_rec, false, &err));
    auto provider_overwrite = rec;
    provider_overwrite.max_current_a.value = 3.0;
    CHECK_FALSE(cache.put(provider_overwrite, false, &err));
    CHECK(*cache.peek(rec.key)->max_current_a.value == Approx(2.5));
    REQUIRE(cache.put(provider_overwrite, true, &err));
    CHECK(*cache.peek(rec.key)->max_current_a.value == Approx(3.0));

    // Canonical JSON serialization & round-trip.
    const std::string json1 = cache.serialize_canonical_json();
    PartDataCache reloaded;
    REQUIRE(reloaded.load_from_string(json1, &err));
    CHECK(reloaded.serialize_canonical_json() == json1);
    const auto* got = reloaded.peek(rec.key);
    REQUIRE(got != nullptr);
    CHECK(got->provenance.excerpt == rec.provenance.excerpt);
    CHECK(got->secondary_provenances.size() == 1);
    CHECK(got->pin_roles.at("3") == "VIN");
    CHECK(*got->max_current_a.value == Approx(3.0));
    CHECK_FALSE(got->dropout_v.has_value());

    // Atomic file persistence.
    const auto dir = make_temp_dir("atomic");
    const std::string path = (dir / "part_cache.json").string();
    REQUIRE(cache.save_to_file(path, &err));

    // Ensure no temp sibling files remain.
    int file_count = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        (void)entry;
        ++file_count;
    }
    CHECK(file_count == 1);

    PartDataCache from_disk;
    REQUIRE(from_disk.load_from_file(path, &err));
    CHECK(from_disk.serialize_canonical_json() == json1);

    // Negative cache TTL expiration test.
    PartThermalElectricalRecord nf;
    nf.key.mpn = "OBSOLETE-XYZ";
    nf.not_found = true;
    nf.provenance.provider = "pcbparts.dev";
    nf.provenance.fetched_utc = "2026-11-01T00:00:00Z";
    nf.provenance.read_method = "structured_field";
    REQUIRE(from_disk.put(nf, false, &err));
    from_disk.reset_stats();

    // 10 days later -> cache hit (negative cache still fresh).
    auto hit_nf = from_disk.get(nf.key, "2026-11-11T00:00:00Z", 30);
    REQUIRE(hit_nf.has_value());
    CHECK(hit_nf->not_found);
    CHECK(from_disk.stats().hits == 1);
    CHECK(from_disk.stats().stale_misses == 0);

    // 31 days later -> stale miss.
    auto stale_nf = from_disk.get(nf.key, "2026-12-02T00:00:00Z", 30);
    CHECK_FALSE(stale_nf.has_value());
    CHECK(from_disk.stats().stale_misses == 1);

    // Strict JSON parser rejection cases.
    PartDataCache strict;
    CHECK_FALSE(strict.load_from_string("{\"schema_version\": 2, \"entries\": {}}", &err));
    CHECK_FALSE(strict.load_from_string("{\"schema_version\": 1, \"schema_version\": 1, \"entries\": {}}", &err));
    CHECK_THAT(err, ContainsSubstring("duplicate"));
    CHECK_FALSE(strict.load_from_string("{\"schema_version\": NaN, \"entries\": {}}", &err));
    CHECK_FALSE(strict.load_from_string("{\"schema_version\": 1, \"entries\": {}} trailing", &err));
    CHECK_FALSE(strict.load_from_string("{\"schema_version\": 01, \"entries\": {}}", &err));
    CHECK_FALSE(strict.load_from_string("{\"schema_version\": 1, \"entries\": {\"wrong_key\": {\"key\": {\"mpn\": \"A\"}, \"provenance\": {\"schema_version\": 1}}}}", &err));
    CHECK_THAT(err, ContainsSubstring("does not match"));
    CHECK_FALSE(strict.load_from_file((dir / "does_not_exist.json").string(), &err));

    // Clean up temp directory.
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("part_data: CompositeCacheProvider layering, deduplication, zero-call repeat & offline fallback",
          "[part_data]") {
    PartDataCache cache;
    PartQueryKey key;
    key.mpn = "TPS54302DDCR";
    key.manufacturer = "Texas Instruments";
    key.value = "TPS54302";
    key.footprint_name = "Package_TO_SOT_SMD:SOT-23-6";
    key.package_hint = "SOT-23-6";

    // Provider 1 (pcbparts.dev): returns electrical ratings, missing thermal data.
    MockProvider pcbparts("pcbparts.dev");
    PartThermalElectricalRecord elec;
    elec.key = key;
    elec.role = PartRole::SwitchingRegulator;
    elec.provenance.provider = "pcbparts.dev";
    elec.provenance.read_method = "structured_field";
    elec.max_current_a = {3.0, PartValueQualification::ExactMax, "cont", "A"};
    elec.dc_resistance_ohm = {0.065, PartValueQualification::TypicalOnly, "HS typ", "ohm"};
    elec.provenance.typical_vs_max_warning = true;
    pcbparts.set_response(key, {PartLookupStatus::Found, elec, false, ""});

    // Provider 2 (zenode.ai): returns manufacturer-reviewed thermal ratings + max Rds_on with citation.
    MockProvider zenode("zenode.ai");
    PartThermalElectricalRecord therm;
    therm.key = key;
    therm.provenance.provider = "zenode.ai";
    therm.provenance.read_method = "datasheet_answer";
    therm.provenance.datasheet_ref = "TI SLVSD21C p.6";
    therm.provenance.reviewed_by_manufacturer = true;
    therm.rds_on_max_ohm = {0.085, PartValueQualification::ExactMax, "25C max", "ohm"};
    therm.theta_ja_c_per_w = {127.0, PartValueQualification::Nominal, "high-K", "C/W"};
    therm.t_j_max_c = {150.0, PartValueQualification::ExactMax, "abs max", "C"};
    zenode.set_response(key, {PartLookupStatus::Found, therm, false, ""});

    CompositeLookupOptions opt;
    opt.now_utc = "2026-12-15T18:00:00Z";
    CompositeCacheProvider composite(cache, {&pcbparts, &zenode}, opt);

    // Run 1 with duplicate keys in same batch: each provider called only once!
    const auto run1 = composite.resolve_all({key, key});
    REQUIRE(run1.size() == 2);
    REQUIRE(run1[0].status == PartLookupStatus::Found);
    REQUIRE(run1[0].record.has_value());
    CHECK_FALSE(run1[0].from_cache);
    CHECK(pcbparts.calls == 1);
    CHECK(zenode.calls == 1);
    CHECK(*run1[0].record->max_current_a.value == Approx(3.0));
    CHECK(*run1[0].record->rds_on_max_ohm.value == Approx(0.085));
    CHECK(*run1[0].record->theta_ja_c_per_w.value == Approx(127.0));
    // Manufacturer-reviewed provenance promoted to primary; catalog provenance retained as secondary.
    CHECK(run1[0].record->provenance.provider == "zenode.ai");
    CHECK(run1[0].record->provenance.typical_vs_max_warning);
    REQUIRE(run1[0].record->secondary_provenances.size() == 1);
    CHECK(run1[0].record->secondary_provenances[0].provider == "pcbparts.dev");

    // Run 2 on the same board: ZERO provider calls!
    cache.reset_stats();
    composite.reset_run_state();
    const auto run2 = composite.resolve_all({key});
    REQUIRE(run2.size() == 1);
    CHECK(run2[0].status == PartLookupStatus::Found);
    CHECK(run2[0].from_cache);
    CHECK(cache.stats().provider_calls == 0);
    CHECK(composite.run_provider_calls() == 0);
    CHECK(cache.stats().hits == 1);
    CHECK(pcbparts.calls == 1);
    CHECK(zenode.calls == 1);

    // OfflineOnlyProvider with allow_fallback_on_unavailable: returns default WITHOUT caching it.
    PartQueryKey uncached_r;
    uncached_r.value = "4k7";
    uncached_r.nominal_resistance_ohm = 4700.0;
    uncached_r.inferred_role = PartRole::Resistor;

    OfflineOnlyProvider offline;
    CHECK(offline.name() == "offline");
    CompositeLookupOptions off_opt;
    off_opt.allow_fallback_on_unavailable = true;
    CompositeCacheProvider off_comp(cache, {&offline}, off_opt);
    const auto off_res = off_comp.lookup(uncached_r);
    CHECK(off_res.status == PartLookupStatus::ProviderUnavailable);
    REQUIRE(off_res.record.has_value());
    CHECK(off_res.record->provenance.read_method == "default");
    CHECK(*off_res.record->nominal_resistance_ohm.value == Approx(4700.0));
    CHECK_FALSE(cache.contains(uncached_r));

    // Budget cap enforcement.
    CompositeLookupOptions cap_opt;
    cap_opt.max_provider_calls = 0;
    CompositeCacheProvider capped(cache, {&pcbparts}, cap_opt);
    const auto cap_res = capped.lookup(uncached_r);
    CHECK(cap_res.status == PartLookupStatus::BudgetExceeded);
}

TEST_CASE("part_data: replay corrected placement inputs without contacting a provider", "[part_data]") {
    const auto pcb = read_kicad_pcb(R"pcb(
(kicad_pcb (version 20240108) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
  (footprint "Test:SOT-23" (layer "F.Cu") (at 10 10)
    (property "Reference" "U2") (property "Value" "Test") (property "MPN" "SYNTH"))
  (footprint "Test:SOT-23" (layer "F.Cu") (at 15 10)
    (property "Reference" "U1") (property "Value" "Test") (property "MPN" "SYNTH")))
)pcb");
    const auto keys = extract_board_part_queries(pcb);
    REQUIRE(keys.size() == 1);
    PartThermalElectricalRecord rec;
    rec.key = keys.front();
    rec.provenance.provider = "synthetic";
    rec.provenance.read_method = "datasheet_answer";
    rec.t_j_max_c = {90, PartValueQualification::ExactMax, "synthetic limit", "C"};
    PartDataCache cache;
    CHECK_FALSE(cache.put(rec));  // No citation.
    rec.provenance.datasheet_ref = "Synthetic table 1";
    rec.t_j_max_c.qualification = PartValueQualification::TypicalOnly;
    CHECK_FALSE(cache.put(rec));
    rec.t_j_max_c.qualification = PartValueQualification::ExactMax;
    REQUIRE(cache.put(rec));
    rec.t_j_max_c.value = 85;
    rec.provenance.user_corrected = true;
    REQUIRE(cache.put(rec));

    PartDataCache replay;
    REQUIRE(replay.load_from_string(cache.serialize_canonical_json()));
    MockProvider provider("synthetic");
    CompositeLookupOptions refresh;
    refresh.refresh = true;
    CompositeCacheProvider resolver(replay, {&provider}, refresh);
    CHECK(resolver.lookup(keys.front()).from_cache);
    CHECK(provider.calls == 0);
    PlaceRouteLoopOptions options;
    options.part_data_cache = &replay;
    std::string source;
    for (const auto mode : {PlacementMode::All, PlacementMode::All, PlacementMode::Off}) {
        options.placement_mode = mode;
        const auto specs = placement_part_thermal_specs(pcb, options, nullptr, source);
        REQUIRE(specs.size() == 2);
        CHECK(specs[0].ref == "U1");
        CHECK(specs[1].ref == "U2");
        CHECK(specs[0].temp_limit_c == 85);
        CHECK(specs[1].temp_limit_c == 85);
        CHECK(source == "cache:synthetic");
        CHECK(replay.stats().provider_calls == 0);
    }
    CHECK(replay.serialize_canonical_json() == cache.serialize_canonical_json());

    const auto bad = compare_against_reference(
        replay, {{keys.front(), "t_j_max_c", 85, PartValueQualification::Nominal}}, 0);
    CHECK_FALSE(bad.passed);
    REQUIRE(bad.details.size() == 1);
    CHECK(bad.details.front().reason == "qualification_mismatch");
    rec.t_j_max_c.unit = "F";
    REQUIRE(replay.put(rec, true));
    const auto wrong_unit = compare_against_reference(
        replay, {{keys.front(), "t_j_max_c", 85, PartValueQualification::ExactMax}}, 0);
    CHECK_FALSE(wrong_unit.passed);
    REQUIRE(wrong_unit.details.size() == 1);
    CHECK(wrong_unit.details.front().reason == "unit_mismatch");
}

TEST_CASE("part_data: AuditSummary enforces <= 2 / 50 error gate and zero typical-as-max",
          "[part_data]") {
    PartDataCache cache;
    std::vector<PartAuditReferenceField> refs;

    // Build 25 distinct parts x 2 fields = 50 reference attributes.
    for (int i = 0; i < 25; ++i) {
        PartThermalElectricalRecord rec;
        rec.key.mpn = "PART-" + std::to_string(i);
        rec.role = PartRole::Inductor;
        rec.provenance.provider = "pcbparts.dev";
        rec.provenance.read_method = "structured_field";
        rec.max_current_a = {2.0 + 0.1 * i, PartValueQualification::ExactMax, "25C", "A"};
        rec.dc_resistance_ohm = {0.02 + 0.001 * i, PartValueQualification::Nominal, "25C", "ohm"};
        REQUIRE(cache.put(rec));

        refs.push_back({rec.key, "max_current_a", 2.0 + 0.1 * i, PartValueQualification::ExactMax, 0.02, 1e-12, true});
        refs.push_back({rec.key, "dc_resistance_ohm", 0.02 + 0.001 * i, PartValueQualification::Nominal, 0.02, 1e-12, false});
    }

    // 0/50 mismatches -> PASS.
    auto s0 = compare_against_reference(cache, refs, 2);
    CHECK(s0.total_checked == 50);
    CHECK(s0.exact_matches == 50);
    CHECK(s0.mismatches == 0);
    CHECK(s0.typical_as_max_violations == 0);
    CHECK(s0.passed);

    // 2/50 value mismatches -> still PASS (<= 2 / 50).
    refs[0].expected_value = 9.99;
    refs[1].expected_value = 9.99;
    auto s2 = compare_against_reference(cache, refs, 2);
    CHECK(s2.mismatches == 2);
    CHECK(s2.passed);

    // 3/50 value mismatches -> FAIL.
    refs[2].expected_value = 9.99;
    auto s3 = compare_against_reference(cache, refs, 2);
    CHECK(s3.mismatches == 3);
    CHECK_FALSE(s3.passed);

    // Typical-as-max violation -> immediate FAIL even when mismatches == 1 <= 2.
    PartDataCache typ_cache;
    PartThermalElectricalRecord mos;
    mos.key.mpn = "MOS-1";
    mos.role = PartRole::Mosfet;
    mos.provenance.provider = "pcbparts.dev";
    mos.provenance.read_method = "structured_field";
    mos.dc_resistance_ohm = {0.030, PartValueQualification::TypicalOnly, "typ", "ohm"};
    REQUIRE(typ_cache.put(mos));

    std::vector<PartAuditReferenceField> typ_ref = {
        {mos.key, "dc_resistance_ohm", 0.030, PartValueQualification::ExactMax, 0.02, 1e-12, true},
    };
    auto styp = compare_against_reference(typ_cache, typ_ref, 2);
    CHECK(styp.mismatches == 1);
    CHECK(styp.typical_as_max_violations == 1);
    CHECK_FALSE(styp.passed);
}

TEST_CASE("part_data: parser edge cases, cross-language JSON, roles, refresh & error paths",
          "[part_data]") {
    // 1. Cross-language JSON fixture formatted identically to tools/part_data_fetch.py.
    const std::string py_json = R"json({
  "entries": {
    "mpn=LM1117-3.3|mfr=TI|val=LM1117|fp=SOT-223|pkg=SOT-223": {
      "derating_curve": [
        {"derating_factor": 1.0, "temp_c": 25.0},
        {"derating_factor": 0.0, "temp_c": 125.0}
      ],
      "key": {
        "footprint_name": "SOT-223",
        "manufacturer": "TI",
        "mpn": "LM1117-3.3",
        "package_hint": "SOT-223",
        "value": "LM1117"
      },
      "not_found": false,
      "pin_roles": {
        "1": "GND",
        "2": "VOUT",
        "3": "VIN"
      },
      "provenance": {
        "datasheet_ref": "TI SNOS412N p.5",
        "excerpt": "Unicode \u0041\u00e9\u2126\uD83D\uDE00 \b\f\/",
        "fetched_utc": "2026-12-15T20:00:00Z",
        "provider": "zenode.ai",
        "read_method": "datasheet_answer",
        "reviewed_by_manufacturer": true,
        "schema_version": 1,
        "source_url": "https://ti.com/lm1117.pdf",
        "typical_vs_max_warning": false,
        "user_corrected": false
      },
      "ratings": {
        "dropout_v": {"conditions": "800mA", "qualification": "exact_max", "unit": "V", "value": 1.3},
        "max_power_w": {"conditions": "Ta=25C", "qualification": "exact_max", "unit": "W", "value": 1.5e0},
        "quiescent_current_a": {"conditions": "nom", "qualification": "nominal", "unit": "A", "value": 5e-3}
      },
      "role": "ldo_regulator",
      "secondary_provenances": []
    }
  },
  "schema_version": 1
})json";

    PartDataCache py_cache;
    std::string err;
    REQUIRE(py_cache.load_from_string(py_json, &err));
    REQUIRE(py_cache.size() == 1);
    const auto all_entries = py_cache.entries();
    REQUIRE(all_entries.size() == 1);
    const auto& ldo = all_entries[0];
    CHECK(ldo.role == PartRole::LdoRegulator);
    REQUIRE(ldo.derated_power_limit_w(75.0).has_value());
    CHECK(*ldo.derated_power_limit_w(75.0) == Approx(0.75));
    CHECK(find_part_rating_field(ldo, "dropout_v") != nullptr);
    CHECK(find_part_rating_field(ldo, "no_such_field") == nullptr);
    CHECK(py_cache.erase(ldo.key));
    CHECK(py_cache.empty());
    py_cache.clear();

    // 2. Strict JSON parser malformed inputs.
    PartDataCache bad;
    const char* malformed_inputs[] = {
        "",
        "[]",
        "{\"schema_version\": 1, \"entries\": []}",
        "{\"schema_version\": 1, \"entries\": {",
        "{\"schema_version\": 1 \"entries\": {}}",
        "{\"schema_version\" 1}",
        "{\"a\": \"unterminated}",
        "{\"a\": \"bad\\xescape\"}",
        "{\"a\": \"ctrl\x01char\"}",
        "{\"a\": \"\\u12\"}",
        "{\"a\": \"\\uZZZZ\"}",
        "{\"a\": \"\\uD800bad\"}",
        "{\"a\": \"\\uD800\\u0041\"}",
        "{\"a\": \"\\uDC00\"}",
        "{\"a\": 1.}",
        "{\"a\": 1e}",
        "{\"a\": [1, 2",
        "{\"a\": [1 2]}",
        "{\"a\": tru}",
        "{\"a\": -}",
        "{\"schema_version\": 1, \"entries\": {\"mpn=A|mfr=|val=|fp=|pkg=\": \"not_obj\"}}",
        "{\"schema_version\": 1, \"entries\": {\"mpn=A|mfr=|val=|fp=|pkg=\": {\"key\": 1, \"provenance\": {}}}}",
        "{\"schema_version\": 1, \"entries\": {\"mpn=A|mfr=|val=|fp=|pkg=\": {\"key\": {\"mpn\": \"A\"}, \"role\": \"bad\", \"provenance\": {}}}}",
        "{\"schema_version\": 1, \"entries\": {\"mpn=A|mfr=|val=|fp=|pkg=\": {\"key\": {\"mpn\": \"A\"}, \"provenance\": {\"provider\": 5}}}}",
        "{\"schema_version\": 1, \"entries\": {\"mpn=A|mfr=|val=|fp=|pkg=\": {\"key\": {\"mpn\": \"A\"}, \"provenance\": {\"user_corrected\": 5}}}}",
        "{\"schema_version\": 1, \"entries\": {\"mpn=A|mfr=|val=|fp=|pkg=\": {\"key\": {\"mpn\": \"A\"}, \"provenance\": {\"schema_version\": 1.5}}}}",
        "{\"schema_version\": 1, \"entries\": {\"mpn=A|mfr=|val=|fp=|pkg=\": {\"key\": {\"mpn\": \"A\"}, \"provenance\": {}, \"ratings\": {\"bad_field\": {}}}}}",
        "{\"schema_version\": 1, \"entries\": {\"mpn=A|mfr=|val=|fp=|pkg=\": {\"key\": {\"mpn\": \"A\"}, \"provenance\": {}, \"ratings\": {\"max_power_w\": {\"value\": \"str\"}}}}}",
        "{\"schema_version\": 1, \"entries\": {\"mpn=A|mfr=|val=|fp=|pkg=\": {\"key\": {\"mpn\": \"A\"}, \"provenance\": {}, \"ratings\": {\"max_power_w\": {\"value\": 1, \"qualification\": \"nope\"}}}}}",
        "{\"schema_version\": 1, \"entries\": {\"mpn=A|mfr=|val=|fp=|pkg=\": {\"key\": {\"mpn\": \"A\"}, \"provenance\": {}, \"derating_curve\": [{\"temp_c\": 25}]}}}",
        "{\"schema_version\": 1, \"entries\": {\"mpn=A|mfr=|val=|fp=|pkg=\": {\"key\": {\"mpn\": \"A\"}, \"provenance\": {}, \"pin_roles\": {\"1\": 99}}}}",
        "{\"schema_version\": 1, \"entries\": {\"mpn=A|mfr=|val=|fp=|pkg=\": {\"key\": {\"mpn\": \"A\"}, \"provenance\": {}, \"secondary_provenances\": 1}}}",
    };
    for (const char* text : malformed_inputs) {
        CHECK_FALSE(bad.load_from_string(text, &err));
    }
    // Excessive nesting depth.
    std::string deep(70, '[');
    deep.append(70, ']');
    CHECK_FALSE(bad.load_from_string(deep, &err));
    CHECK_FALSE(bad.save_to_file("", &err));

    // 3. Additional passive notations (Greek mu, Ohm sign, embedded multipliers, bare units).
    CHECK(*parse_passive_value("10\xCE\xBC""F")->capacitance_f == Approx(10e-6));
    CHECK(*parse_passive_value("330\xE2\x84\xA6")->resistance_ohm == Approx(330.0));
    CHECK(*parse_passive_value("2R2")->resistance_ohm == Approx(2.2));
    CHECK(*parse_passive_value("1n5")->capacitance_f == Approx(1.5e-9));
    CHECK(*parse_passive_value("4p7")->capacitance_f == Approx(4.7e-12));
    CHECK(*parse_passive_value("1F")->capacitance_f == Approx(1.0));
    CHECK(*parse_passive_value("1H")->inductance_h == Approx(1.0));
    CHECK(*parse_passive_value("100ohm")->resistance_ohm == Approx(100.0));
    CHECK(*parse_passive_value("2.2G")->resistance_ohm == Approx(2.2e9));
    CHECK(*parse_passive_value("4u7f")->capacitance_f == Approx(4.7e-6));
    CHECK(*parse_passive_value("2u2h")->inductance_h == Approx(2.2e-6));
    CHECK(*parse_passive_value("4k7ohm")->resistance_ohm == Approx(4700.0));
    CHECK_FALSE(parse_passive_value("4k7zz").has_value());
    CHECK_FALSE(parse_passive_value("4q7").has_value());

    // 4. All board role inferences and package hints.
    const std::string roles_pcb = R"kicad(
(kicad_pcb (version 20240108) (generator "pcbnew")
  (layers (0 "F.Cu" signal))
  (footprint "Inductor_SMD:L_0805" (layer "F.Cu") (at 0 0) (property "Reference" "FB1") (property "Value" "600R"))
  (footprint "Fuse:Fuse_1206" (layer "F.Cu") (at 1 0) (property "Reference" "F1") (property "Value" "2A"))
  (footprint "Crystal:Crystal_SMD_3225" (layer "F.Cu") (at 2 0) (property "Reference" "Y1") (property "Value" "16MHz"))
  (footprint "Connector_PinHeader:PinHeader_1x04" (layer "F.Cu") (at 3 0) (property "Reference" "J1") (property "Value" "Conn"))
  (footprint "Diode_SMD:D_SOD-123" (layer "F.Cu") (at 4 0) (property "Reference" "D2") (property "Value" "1N4148"))
  (footprint "Package_TO_SOT_SMD:SOT-23" (layer "F.Cu") (at 5 0) (property "Reference" "Q2") (property "Value" "2N3904"))
  (footprint "Package_TO_SOT_SMD:SOT-223" (layer "F.Cu") (at 6 0) (property "Reference" "U3") (property "Value" "AMS1117-3.3"))
  (footprint "Package_BGA:BGA-256_17x17mm" (layer "F.Cu") (at 7 0) (property "Reference" "U4") (property "Value" "ICE40UP5K"))
  (footprint "Package_SO:SOIC-8_3.9x4.9mm" (layer "F.Cu") (at 8 0) (property "Reference" "U5") (property "Value" "LM358"))
  (footprint "TestPoint:TestPoint_Pad" (layer "F.Cu") (at 9 0) (property "Reference" "TP1") (property "Value" "TP"))
)
)kicad";
    const auto role_queries = extract_board_part_queries(read_kicad_pcb(roles_pcb));
    REQUIRE(role_queries.size() == 10);
    std::map<std::string, PartRole> by_val;
    for (const auto& q : role_queries) by_val[q.value] = q.inferred_role;
    CHECK(by_val["600R"] == PartRole::FerriteBead);
    CHECK(by_val["2A"] == PartRole::Fuse);
    CHECK(by_val["16MHz"] == PartRole::Crystal);
    CHECK(by_val["Conn"] == PartRole::Connector);
    CHECK(by_val["1N4148"] == PartRole::Diode);
    CHECK(by_val["2N3904"] == PartRole::Bjt);
    CHECK(by_val["AMS1117-3.3"] == PartRole::LdoRegulator);
    CHECK(by_val["ICE40UP5K"] == PartRole::Fpga);
    CHECK(by_val["LM358"] == PartRole::IcOther);
    CHECK(by_val["TP"] == PartRole::Unknown);

    // 5. CompositeCacheProvider: refresh + user_corrected protection, NotFound negative cache, InvalidResponse.
    PartDataCache c;
    PartQueryKey ku;
    ku.mpn = "USER-LOCKED";
    PartThermalElectricalRecord ru;
    ru.key = ku;
    ru.role = PartRole::Resistor;
    ru.provenance.provider = "user";
    ru.provenance.read_method = "user_correction";
    ru.provenance.user_corrected = true;
    ru.max_power_w = {0.5, PartValueQualification::ExactMax, "", "W"};
    REQUIRE(c.put(ru));

    PartQueryKey k_nf;
    k_nf.mpn = "NO-SUCH-PART";
    PartQueryKey k_inv;
    k_inv.mpn = "BAD-RESP-PART";
    PartQueryKey k_upg;
    k_upg.mpn = "UPGRADE-PART";

    MockProvider p1("p1");
    MockProvider p2("p2");

    // Invalid response (typical in max field) rejected by composite provider.
    PartThermalElectricalRecord bad_rec;
    bad_rec.key = k_inv;
    bad_rec.rds_on_max_ohm = {0.05, PartValueQualification::TypicalOnly, "", "ohm"};
    p1.set_response(k_inv, {PartLookupStatus::Found, bad_rec, false, ""});
    p2.set_response(k_inv, {PartLookupStatus::InvalidResponse, std::nullopt, false, "parse err"});

    // Non-authoritative merge upgrading TypicalOnly -> ExactMax.
    PartThermalElectricalRecord upg1;
    upg1.key = k_upg;
    upg1.dc_resistance_ohm = {0.04, PartValueQualification::TypicalOnly, "", "ohm"};
    upg1.provenance.read_method = "structured_field";
    PartThermalElectricalRecord upg2;
    upg2.key = k_upg;
    upg2.role = PartRole::Mosfet;
    upg2.dc_resistance_ohm = {0.06, PartValueQualification::ExactMax, "", "ohm"};
    upg2.theta_ja_c_per_w = {60.0, PartValueQualification::Nominal, "", "C/W"};
    upg2.t_j_max_c = {150.0, PartValueQualification::ExactMax, "", "C"};
    upg2.derating_curve = {{25.0, 1.0}, {150.0, 0.0}};
    upg2.pin_roles = {{"1", "G"}};
    upg2.provenance.read_method = "structured_field";
    p1.set_response(k_upg, {PartLookupStatus::Found, upg1, false, ""});
    p2.set_response(k_upg, {PartLookupStatus::Found, upg2, false, ""});

    CompositeLookupOptions ropt;
    ropt.refresh = true;
    ropt.now_utc = "2026-12-15T20:00:00Z";
    CompositeCacheProvider comp(c, {&p1, &p2}, ropt);

    const auto out_u = comp.lookup(ku);
    CHECK(out_u.from_cache);
    CHECK(p1.calls == 0);

    const auto out_nf = comp.lookup(k_nf);
    CHECK(out_nf.status == PartLookupStatus::NotFound);
    REQUIRE(c.peek(k_nf) != nullptr);
    CHECK(c.peek(k_nf)->not_found);

    const auto out_inv = comp.lookup(k_inv);
    CHECK(out_inv.status == PartLookupStatus::InvalidResponse);
    CHECK_FALSE(c.contains(k_inv));

    const auto out_upg = comp.lookup(k_upg);
    REQUIRE(out_upg.status == PartLookupStatus::Found);
    CHECK(out_upg.record->dc_resistance_ohm.qualification == PartValueQualification::ExactMax);
    CHECK(out_upg.record->role == PartRole::Mosfet);
    CHECK(out_upg.record->pin_roles.at("1") == "G");

    // Audit missing entry + missing field.
    const auto audit_miss = compare_against_reference(
        c,
        {
            {k_inv, "max_power_w", 1.0, PartValueQualification::ExactMax, 0.02, 1e-12, true},
            {ku, "theta_ja_c_per_w", 50.0, PartValueQualification::Nominal, 0.02, 1e-12, false},
        },
        0);
    CHECK_FALSE(audit_miss.passed);
    CHECK(audit_miss.missing_fields == 2);
}

TEST_CASE("part_data: local_pdf multi-type cache replay and five negative gates",
          "[part_data][local_datasheets]") {
    const auto pcb = read_kicad_pcb(R"pcb(
(kicad_pcb (version 20240108) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
  (footprint "Package_TO_SOT_SMD:SOT-23" (layer "F.Cu") (at 10 10)
    (property "Reference" "Q1") (property "Value" "AO3400A")
    (property "MPN" "AO3400A") (property "Manufacturer" "Alpha & Omega Semiconductor"))
  (footprint "Package_SON:WSON-8-1EP_2x2mm_P0.5mm_EP0.9x1.6mm" (layer "F.Cu") (at 20 10)
    (property "Reference" "U1") (property "Value" "TPS62162DSG")
    (property "MPN" "TPS62162DSGR") (property "Manufacturer" "Texas Instruments"))
  (footprint "Diode_SMD:D_SOD-123" (layer "F.Cu") (at 30 10)
    (property "Reference" "D1") (property "Value" "MBR0530")
    (property "MPN" "MBR0530") (property "Manufacturer" "onsemi")))
)pcb");
    const auto keys = extract_board_part_queries(pcb);
    REQUIRE(keys.size() == 3);

    PartDataCache cache;
    std::vector<PartAuditReferenceField> refs;
    for (const auto& key : keys) {
        PartThermalElectricalRecord rec;
        rec.key = key;
        rec.provenance.provider = "local_pdf";
        rec.provenance.read_method = "datasheet_answer";
        rec.provenance.fetched_utc = "2026-12-20T00:00:00Z";
        if (key.mpn == "AO3400A") {
            rec.role = PartRole::Mosfet;
            rec.provenance.datasheet_ref = "AO3400A.pdf p. 1";
            rec.v_in_max_v = {30.0, PartValueQualification::ExactMax, "local_pdf: AO3400A.pdf p. 1", "V"};
            rec.max_current_a = {5.7, PartValueQualification::ExactMax, "local_pdf: AO3400A.pdf p. 1", "A"};
            rec.rds_on_max_ohm = {0.0265, PartValueQualification::ExactMax, "local_pdf: AO3400A.pdf p. 2", "ohm"};
            rec.max_power_w = {1.4, PartValueQualification::ExactMax, "local_pdf: AO3400A.pdf p. 1", "W"};
            rec.theta_ja_c_per_w = {70.0, PartValueQualification::Nominal, "local_pdf: AO3400A.pdf p. 1", "C/W"};
            rec.t_j_max_c = {150.0, PartValueQualification::ExactMax, "local_pdf: AO3400A.pdf p. 1", "C"};
            refs.push_back({key, "rds_on_max_ohm", 0.0265, PartValueQualification::ExactMax, 0.0, 0.0, true});
            refs.push_back({key, "max_current_a", 5.7, PartValueQualification::ExactMax, 0.0, 0.0, true});
            refs.push_back({key, "max_power_w", 1.4, PartValueQualification::ExactMax, 0.0, 0.0, true});
            refs.push_back({key, "t_j_max_c", 150.0, PartValueQualification::ExactMax, 0.0, 0.0, true});
        } else if (key.mpn == "TPS62162DSGR") {
            rec.role = PartRole::SwitchingRegulator;
            rec.provenance.datasheet_ref = "TPS62162DSGR.pdf p. 1";
            rec.v_in_min_v = {3.0, PartValueQualification::MinGuaranteed, "local_pdf: TPS62162DSGR.pdf p. 1", "V"};
            rec.v_in_max_v = {17.0, PartValueQualification::ExactMax, "local_pdf: TPS62162DSGR.pdf p. 1", "V"};
            rec.v_out_nominal_v = {3.3, PartValueQualification::Nominal, "local_pdf: TPS62162DSGR.pdf p. 1", "V"};
            rec.max_current_a = {1.0, PartValueQualification::ExactMax, "local_pdf: TPS62162DSGR.pdf p. 1", "A"};
            rec.theta_ja_c_per_w = {61.8, PartValueQualification::Nominal, "local_pdf: TPS62162DSGR.pdf p. 1", "C/W"};
            rec.t_j_max_c = {125.0, PartValueQualification::ExactMax, "local_pdf: TPS62162DSGR.pdf p. 1", "C"};
            refs.push_back({key, "v_in_min_v", 3.0, PartValueQualification::MinGuaranteed, 0.0, 0.0, false});
            refs.push_back({key, "v_in_max_v", 17.0, PartValueQualification::ExactMax, 0.0, 0.0, true});
            refs.push_back({key, "theta_ja_c_per_w", 61.8, PartValueQualification::Nominal, 0.0, 0.0, false});
        } else {
            rec.role = PartRole::Diode;
            rec.provenance.datasheet_ref = "MBR0530.pdf p. 1";
            rec.v_in_max_v = {30.0, PartValueQualification::ExactMax, "local_pdf: MBR0530.pdf p. 1", "V"};
            rec.max_current_a = {0.5, PartValueQualification::ExactMax, "local_pdf: MBR0530.pdf p. 1", "A"};
            rec.dropout_v = {0.43, PartValueQualification::ExactMax, "local_pdf: MBR0530.pdf p. 2", "V"};
            rec.theta_ja_c_per_w = {206.0, PartValueQualification::Nominal, "local_pdf: MBR0530.pdf p. 1", "C/W"};
            refs.push_back({key, "dropout_v", 0.43, PartValueQualification::ExactMax, 0.0, 0.0, true});
        }
        REQUIRE(cache.put(rec));
    }

    // 1. Missing citation refusal for datasheet_answer.
    PartThermalElectricalRecord uncited;
    uncited.key.mpn = "UNCITED-1";
    uncited.provenance.provider = "local_pdf";
    uncited.provenance.read_method = "datasheet_answer";
    uncited.max_current_a = {1.0, PartValueQualification::ExactMax, "no ref", "A"};
    CHECK_FALSE(cache.put(uncited));

    // 2. Typical value in maximum-bound fields refused across all max fields.
    PartThermalElectricalRecord typ_rds;
    typ_rds.key.mpn = "TYP-TRAP";
    typ_rds.provenance.provider = "local_pdf";
    typ_rds.provenance.read_method = "datasheet_answer";
    typ_rds.provenance.datasheet_ref = "TYP-TRAP.pdf p. 1";
    typ_rds.rds_on_max_ohm = {0.018, PartValueQualification::TypicalOnly, "typ only", "ohm"};
    CHECK_FALSE(cache.put(typ_rds));

    // 3. Corrected value override wins over subsequent non-forced updates and refresh.
    PartThermalElectricalRecord corrected = *cache.peek(keys[0]);
    corrected.provenance.user_corrected = true;
    corrected.t_j_max_c = {120.0, PartValueQualification::ExactMax, "user derating override", "C"};
    REQUIRE(cache.put(corrected));
    PartThermalElectricalRecord overwrite = corrected;
    overwrite.provenance.user_corrected = false;
    overwrite.t_j_max_c = {150.0, PartValueQualification::ExactMax, "stale sheet", "C"};
    CHECK_FALSE(cache.put(overwrite, false));
    REQUIRE(cache.peek(keys[0])->t_j_max_c.value == Approx(120.0));

    // Restore original value for reference audit check and test canonical replay.
    REQUIRE(cache.put(overwrite, true));
    const auto audit = compare_against_reference(cache, refs, 0);
    CHECK(audit.passed);
    CHECK(audit.exact_matches == static_cast<int>(refs.size()));
    CHECK(audit.typical_as_max_violations == 0);

    // 4. Unreachable provider graceful offline handling does not cache a fake miss.
    PartDataCache replay;
    const std::string canonical = cache.serialize_canonical_json();
    REQUIRE(replay.load_from_string(canonical));
    OfflineOnlyProvider offline;
    CompositeLookupOptions opt;
    opt.now_utc = "2026-12-20T00:00:00Z";
    CompositeCacheProvider resolver(replay, {&offline}, opt);
    PartQueryKey missing_key;
    missing_key.mpn = "MISSING-OFFLINE";
    const auto miss_res = resolver.lookup(missing_key);
    CHECK(miss_res.status == PartLookupStatus::ProviderUnavailable);
    CHECK_FALSE(replay.contains(missing_key));

    // 5. Complete cache & PlacementMode::Off repeated placements make zero provider calls.
    replay.reset_stats();
    resolver.reset_run_state();
    for (const auto& key : keys) {
        const auto hit = resolver.lookup(key);
        CHECK(hit.status == PartLookupStatus::Found);
        CHECK(hit.from_cache);
    }
    CHECK(resolver.run_provider_calls() == 0);
    CHECK(replay.stats().provider_calls == 0);

    PlaceRouteLoopOptions loop_opt;
    loop_opt.part_data_cache = &replay;
    std::string prov;
    for (const auto mode : {PlacementMode::All, PlacementMode::All, PlacementMode::Off}) {
        loop_opt.placement_mode = mode;
        const auto specs = placement_part_thermal_specs(pcb, loop_opt, nullptr, prov);
        REQUIRE(specs.size() == 3);
        CHECK(prov == "cache:local_pdf");
        CHECK(replay.stats().provider_calls == 0);
    }
    CHECK(replay.serialize_canonical_json() == canonical);
}

TEST_CASE("part_data: rated voltage and DC-bias capacitance schema, interpolation and validation",
          "[part_data][item342]") {
    PartThermalElectricalRecord rec;
    rec.key.mpn = "GRM188R61A106ME69D";
    rec.key.manufacturer = "Murata";
    rec.key.value = "10u 10V";
    rec.key.footprint_name = "Capacitor_SMD:C_0603_1608Metric";
    rec.key.package_hint = "0603";
    rec.role = PartRole::Capacitor;
    rec.provenance.provider = "manufacturer";
    rec.provenance.datasheet_ref = "Murata GRM188R61A106ME69 datasheet p.2";
    rec.provenance.read_method = "datasheet_answer";
    rec.provenance.fetched_utc = "2026-12-25T00:00:00Z";
    rec.nominal_capacitance_f = {10e-6, PartValueQualification::Nominal, "1 kHz, 0.5 Vrms", "F"};
    rec.rated_voltage_v = {10.0, PartValueQualification::ExactMax, "DC rated -55..85C", "V"};
    rec.dc_bias_capacitance.qualification = PartValueQualification::TypicalOnly;
    rec.dc_bias_capacitance.conditions = "1 kHz, 0.5 Vrms, 25 C";
    rec.dc_bias_capacitance.source = "Murata SimSurfing DC bias characteristic";
    rec.dc_bias_capacitance.points = {{0.0, 10e-6}, {2.0, 8.0e-6}, {5.0, 5.0e-6}, {10.0, 2.5e-6}};

    std::vector<std::string> errs;
    REQUIRE(validate_part_record(rec, &errs));
    CHECK(errs.empty());

    // Exact points and linear interpolation (sign-invariant for negative rails).
    REQUIRE(rec.capacitance_at_dc_bias_f(0.0).has_value());
    CHECK(*rec.capacitance_at_dc_bias_f(0.0) == Approx(10e-6));
    REQUIRE(rec.capacitance_at_dc_bias_f(3.5).has_value());
    CHECK(*rec.capacitance_at_dc_bias_f(3.5) == Approx(6.5e-6));
    REQUIRE(rec.capacitance_at_dc_bias_f(-5.0).has_value());
    CHECK(*rec.capacitance_at_dc_bias_f(-5.0) == Approx(5.0e-6));
    // Never extrapolates beyond measured curve range.
    CHECK_FALSE(rec.capacitance_at_dc_bias_f(12.0).has_value());
    CHECK_FALSE(rec.capacitance_at_dc_bias_f(std::numeric_limits<double>::quiet_NaN()).has_value());

    // Lookup by canonical rating field name.
    const PartQualifiedValue* rv = find_part_rating_field(rec, "rated_voltage_v");
    REQUIRE(rv != nullptr);
    REQUIRE(rv->value.has_value());
    CHECK(*rv->value == Approx(10.0));

    // Canonical JSON round-trip preserves rated_voltage_v and dc_bias_capacitance byte-for-byte.
    PartDataCache cache;
    REQUIRE(cache.put(rec));
    const std::string json1 = cache.serialize_canonical_json();
    CHECK_THAT(json1, ContainsSubstring("\"rated_voltage_v\""));
    CHECK_THAT(json1, ContainsSubstring("\"dc_bias_capacitance\""));
    PartDataCache cache2;
    std::string load_err;
    REQUIRE(cache2.load_from_string(json1, &load_err));
    CHECK(cache2.serialize_canonical_json() == json1);
    const auto* got = cache2.peek(rec.key);
    REQUIRE(got != nullptr);
    REQUIRE(got->rated_voltage_v.value.has_value());
    CHECK(*got->rated_voltage_v.value == Approx(10.0));
    REQUIRE(got->dc_bias_capacitance.points.size() == 4);
    CHECK(got->dc_bias_capacitance.source == "Murata SimSurfing DC bias characteristic");
    CHECK(got->dc_bias_capacitance.qualification == PartValueQualification::TypicalOnly);

    // Validation rejections: TypicalOnly rated_voltage_v, negative voltage, non-increasing DC bias, missing source.
    PartThermalElectricalRecord bad_typ = rec;
    bad_typ.rated_voltage_v.qualification = PartValueQualification::TypicalOnly;
    CHECK_FALSE(validate_part_record(bad_typ));

    PartThermalElectricalRecord bad_neg = rec;
    bad_neg.rated_voltage_v.value = -5.0;
    CHECK_FALSE(validate_part_record(bad_neg));

    PartThermalElectricalRecord bad_order = rec;
    bad_order.dc_bias_capacitance.points = {{2.0, 8e-6}, {2.0, 6e-6}};
    CHECK_FALSE(validate_part_record(bad_order));

    PartThermalElectricalRecord bad_src = rec;
    bad_src.dc_bias_capacitance.source.clear();
    bad_src.provenance.datasheet_ref.clear();
    bad_src.provenance.source_url.clear();
    bad_src.provenance.read_method = "structured_field";
    CHECK_FALSE(validate_part_record(bad_src));

    // Omitted or explicit "unknown" qualification on dc_bias_capacitance is rejected.
    PartThermalElectricalRecord bad_unknown_q = rec;
    bad_unknown_q.dc_bias_capacitance.qualification = PartValueQualification::Unknown;
    CHECK_FALSE(validate_part_record(bad_unknown_q));
    CHECK_FALSE(cache.put(bad_unknown_q));

    const std::string omitted_q_json = R"({
      "schema_version": 1,
      "entries": {
        "mpn=CAP-OMIT|mfr=|val=10UF|fp=C_0603|pkg=0603": {
          "key": {"mpn": "CAP-OMIT", "manufacturer": "", "value": "10uF", "footprint_name": "C_0603", "package_hint": "0603"},
          "role": "capacitor",
          "provenance": {"provider": "manufacturer", "datasheet_ref": "DS p.2", "read_method": "datasheet_answer", "schema_version": 1},
          "ratings": {"rated_voltage_v": {"value": 10, "qualification": "exact_max", "unit": "V"}},
          "dc_bias_capacitance": {"source": "DS p.2", "points": [{"dc_voltage_v": 0, "capacitance_f": 1e-5}, {"dc_voltage_v": 5, "capacitance_f": 5e-6}]}
        }
      }
    })";
    PartDataCache reject_cache;
    std::string reject_err;
    CHECK_FALSE(reject_cache.load_from_string(omitted_q_json, &reject_err));
    CHECK_THAT(reject_err, ContainsSubstring("qualification"));

    const std::string explicit_unknown_json = R"({
      "schema_version": 1,
      "entries": {
        "mpn=CAP-UNK|mfr=|val=10UF|fp=C_0603|pkg=0603": {
          "key": {"mpn": "CAP-UNK", "manufacturer": "", "value": "10uF", "footprint_name": "C_0603", "package_hint": "0603"},
          "role": "capacitor",
          "provenance": {"provider": "manufacturer", "datasheet_ref": "DS p.2", "read_method": "datasheet_answer", "schema_version": 1},
          "ratings": {"rated_voltage_v": {"value": 10, "qualification": "exact_max", "unit": "V"}},
          "dc_bias_capacitance": {"qualification": "unknown", "source": "DS p.2", "points": [{"dc_voltage_v": 0, "capacitance_f": 1e-5}, {"dc_voltage_v": 5, "capacitance_f": 5e-6}]}
        }
      }
    })";
    reject_err.clear();
    CHECK_FALSE(reject_cache.load_from_string(explicit_unknown_json, &reject_err));
    CHECK_THAT(reject_err, ContainsSubstring("qualification"));
}
