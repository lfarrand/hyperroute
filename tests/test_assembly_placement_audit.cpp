// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "kr/assembly_placement_audit.hpp"
#include "kr/audit_report.hpp"
#include "kr/cli.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;

namespace {

// Self-contained FNV-1a + SHA-256 file digest for zero-mutation verification.
std::string sha256_hex(std::string_view data) {
    static constexpr std::uint32_t kK[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };
    auto rotr = [](std::uint32_t x, unsigned n) { return (x >> n) | (x << (32u - n)); };
    std::uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };

    std::vector<std::uint8_t> msg(data.begin(), data.end());
    const std::uint64_t bit_len = static_cast<std::uint64_t>(msg.size()) * 8u;
    msg.push_back(0x80u);
    while ((msg.size() % 64u) != 56u) msg.push_back(0x00u);
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<std::uint8_t>((bit_len >> (i * 8)) & 0xffu));
    }

    for (std::size_t chunk = 0; chunk < msg.size(); chunk += 64u) {
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            const std::size_t off = chunk + static_cast<std::size_t>(i) * 4u;
            w[i] = (static_cast<std::uint32_t>(msg[off]) << 24) |
                   (static_cast<std::uint32_t>(msg[off + 1]) << 16) |
                   (static_cast<std::uint32_t>(msg[off + 2]) << 8) |
                   static_cast<std::uint32_t>(msg[off + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        std::uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t t1 = hh + S1 + ch + kK[i] + w[i];
            const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t t2 = S0 + maj;
            hh = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = b;
            b = a;
            a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    std::ostringstream os;
    os << std::hex << std::setfill('0');
    for (std::uint32_t v : h) os << std::setw(8) << v;
    return os.str();
}

std::string read_file_bytes(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    REQUIRE(ifs.good());
    std::ostringstream ss;
    ss << ifs.rdbuf();
    return ss.str();
}

void write_file_bytes(const std::filesystem::path& path, std::string_view text) {
    std::ofstream ofs(path, std::ios::binary);
    REQUIRE(ofs.good());
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
    REQUIRE(ofs.good());
}

struct TempDir {
    std::filesystem::path dir;
    explicit TempDir(const char* name) {
        dir = std::filesystem::temp_directory_path() / ("kr_item124_" + std::string(name));
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
    std::filesystem::path at(const char* file) const { return dir / file; }
};

std::string make_solder_heat_fixture_pcb() {
    return R"((kicad_pcb (version 20240108) (generator "test")
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
    (46 "B.CrtYd" user)
    (47 "F.CrtYd" user)
    (48 "B.Fab" user)
    (49 "F.Fab" user)
  )
  (net 0 "")
  (net 1 "VBUS")
  (net 2 "GND")
  (net 3 "SIG")
  (gr_rect (start 0 0) (end 60 50) (layer "Edge.Cuts"))

  (footprint "Package_TO_SOT_SMD:TO-252-2" (layer "F.Cu") (at 20 20)
    (property "Reference" "Q1")
    (property "Value" "MOSFET")
    (fp_rect (start -3.5 -3.5) (end 3.5 3.5) (layer "F.CrtYd"))
    (pad "1" smd rect (at -2.28 4.0) (size 1.0 1.2) (layers "F.Cu" "F.Paste" "F.Mask") (net 3 "SIG"))
    (pad "2" smd rect (at 0 0) (size 5.0 4.0) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VBUS") (zone_connect 2))
  )

  (footprint "Resistor_SMD:R_0603_1608Metric" (layer "F.Cu") (at 15 20)
    (property "Reference" "R1")
    (property "Value" "10k")
    (fp_rect (start -1.45 -0.75) (end 1.45 0.75) (layer "F.CrtYd"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 3 "SIG"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 26 20)
    (property "Reference" "C1")
    (property "Value" "100n")
    (fp_rect (start -1.45 -0.75) (end 1.45 0.75) (layer "F.CrtYd"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VBUS"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Resistor_SMD:R_0603_1608Metric" (layer "F.Cu") (at 34 20)
    (property "Reference" "R2")
    (property "Value" "10k")
    (fp_rect (start -1.45 -0.75) (end 1.45 0.75) (layer "F.CrtYd"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 3 "SIG"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Resistor_SMD:R_0603_1608Metric" (layer "B.Cu") (at 15 20)
    (property "Reference" "R3")
    (property "Value" "10k")
    (fp_rect (start -1.45 -0.75) (end 1.45 0.75) (layer "B.CrtYd"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "B.Cu" "B.Paste" "B.Mask") (net 3 "SIG"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "B.Cu" "B.Paste" "B.Mask") (net 2 "GND"))
  )

  (footprint "Connector_PinHeader_2.54mm:PinHeader_1x02_P2.54mm_Vertical" (layer "F.Cu") (at 45 38)
    (property "Reference" "J1")
    (property "Value" "PWR_IN")
    (pad "1" thru_hole oval (at 0 0) (size 3.0 2.0) (drill 1.2) (layers "*.Cu" "*.Mask") (net 2 "GND"))
    (pad "2" thru_hole circle (at 4 0) (size 2.5 2.5) (drill 1.2) (layers "*.Cu" "*.Mask") (net 1 "VBUS"))
  )

  (footprint "Resistor_SMD:R_0603_1608Metric" (layer "B.Cu") (at 41 38)
    (property "Reference" "R4")
    (property "Value" "4k7")
    (fp_rect (start -1.45 -0.75) (end 1.45 0.75) (layer "B.CrtYd"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "B.Cu" "B.Paste" "B.Mask") (net 3 "SIG"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "B.Cu" "B.Paste" "B.Mask") (net 2 "GND"))
  )

  (zone (net 2) (net_name "GND") (layer "F.Cu") (connect_pads yes (clearance 0.2))
    (polygon (pts (xy 40 33) (xy 52 33) (xy 52 43) (xy 40 43)))
    (filled_polygon (layer "F.Cu") (pts (xy 40 33) (xy 52 33) (xy 52 43) (xy 40 43)))
  )
))";
}

std::string make_hole_covered_fixture_pcb() {
    return R"((kicad_pcb (version 20240108) (generator "test")
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
    (46 "B.CrtYd" user)
    (47 "F.CrtYd" user)
    (48 "B.Fab" user)
    (49 "F.Fab" user)
  )
  (net 0 "")
  (net 1 "GND")
  (gr_rect (start 0 0) (end 80 60) (layer "Edge.Cuts"))

  (footprint "MountingHole:MountingHole_3.2mm_M3" (layer "F.Cu") (at 30 30)
    (property "Reference" "MH1")
    (property "Value" "M3")
    (pad "1" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers "*.Cu" "*.Mask"))
  )

  (footprint "MountingHole:MountingHole_3.2mm_M3" (layer "F.Cu") (at 24 30)
    (property "Reference" "MH2")
    (property "Value" "M3")
    (pad "1" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers "*.Cu" "*.Mask"))
  )

  (footprint "MountingHole:MountingHole_3.2mm_M3" (layer "F.Cu") (at 10 10)
    (property "Reference" "MH3")
    (property "Value" "M3")
    (pad "1" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers "*.Cu" "*.Mask"))
  )

  (footprint "MountingHole:MountingHole_3.2mm_M3" (layer "F.Cu") (at 65 40)
    (property "Reference" "MH4")
    (property "Value" "M3")
    (pad "1" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers "*.Cu" "*.Mask"))
  )

  (footprint "RF_Module:ESP32-WROOM-32" (layer "F.Cu") (at 35 31)
    (property "Reference" "MOD1")
    (property "Value" "ESP32-WROOM-32")
    (fp_rect (start -10 -9) (end 10 9) (layer "F.CrtYd"))
    (pad "1" smd rect (at -8 6) (size 1.0 1.0) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "GND"))
  )

  (footprint "Custom:Daughterboard_SOM" (layer "B.Cu") (at 65 40)
    (property "Reference" "U_SOM")
    (property "Value" "SOM_Card")
    (fp_rect (start -6 -5) (end 6 5) (layer "B.Fab"))
    (pad "1" smd rect (at -4 4) (size 1.0 1.0) (layers "B.Cu" "B.Paste" "B.Mask") (net 1 "GND"))
  )
))";
}

std::string make_hole_head_clear_fixture_pcb() {
    return R"((kicad_pcb (version 20240108) (generator "test")
  (layers
    (0 "F.Cu" signal)
    (4 "In1.Cu" signal)
    (6 "In2.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
    (47 "F.CrtYd" user)
  )
  (net 0 "")
  (net 1 "GND")
  (net 2 "SIG1")
  (net 3 "SIG2")
  (gr_rect (start 0 0) (end 90 90) (layer "Edge.Cuts"))

  (footprint "MountingHole:MountingHole_3.2mm_M3_Pad" (layer "F.Cu") (at 50 50)
    (property "Reference" "H1")
    (property "Value" "M3")
    (pad "1" thru_hole circle (at 0 0) (size 5.0 5.0) (drill 3.2) (layers "*.Cu" "*.Mask") (net 1 "GND"))
  )

  (footprint "MountingHole:MountingHole_2.2mm_M2" (layer "F.Cu") (at 15 15)
    (property "Reference" "H2")
    (property "Value" "M2")
    (pad "1" np_thru_hole circle (at 0 0) (size 2.2 2.2) (drill 2.2) (layers "*.Cu" "*.Mask"))
  )

  (footprint "Resistor_SMD:R_0603_1608Metric" (layer "F.Cu") (at 52.5 52.0)
    (property "Reference" "R10")
    (property "Value" "1k")
    (fp_rect (start -1.4 -0.7) (end 1.4 0.7) (layer "F.CrtYd"))
    (pad "1" smd rect (at -0.5 0) (size 1.0 1.0) (layers "F.Cu" "F.Paste" "F.Mask") (net 3 "SIG2"))
    (pad "2" smd rect (at 0.5 0) (size 1.0 1.0) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "GND"))
  )

  (via (at 52.5 50.0) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
  (via (at 50.0 53.0) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))
  (via (at 51.5 50.0) (size 0.6) (drill 0.3) (layers "In1.Cu" "In2.Cu") (net 2))
  (via (at 54.0 50.0) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
  (via (at 17.3 15.0) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
))";
}

}  // namespace

TEST_CASE("solder-heat-near reports exact edge-to-edge mm and respects configurable thresholds",
          "[assembly_placement_audit]") {
    const KiCadPcb pcb = read_kicad_pcb(make_solder_heat_fixture_pcb());
    const auto rep = audit_assembly_placement(pcb);

    CHECK(rep.enabled);
    CHECK(rep.read_only);
    CHECK(rep.counts.hole_covered == 0);
    CHECK(rep.counts.hole_head_clear == 0);
    REQUIRE(rep.counts.solder_heat_near == 3);

    auto find_pair = [&](std::string_view p, std::string_view s) -> const AssemblyPlacementFinding* {
        for (const auto& f : rep.findings) {
            if (f.primary_ref == p && f.secondary_ref == s) return &f;
        }
        return nullptr;
    };

    // R1.2 right edge at x=16.2, Q1.2 left edge at x=17.5 -> 1.300 mm.
    const auto* r1_q1 = find_pair("R1", "Q1");
    REQUIRE(r1_q1 != nullptr);
    CHECK(r1_q1->audit_class == AssemblyAuditClass::SolderHeatNear);
    CHECK(r1_q1->severity == AssemblyAuditSeverity::Warning);
    CHECK_FALSE(r1_q1->refusal);
    CHECK(r1_q1->primary_pad == "2");
    CHECK(r1_q1->secondary_pad == "2");
    CHECK(r1_q1->layer == "F.Cu");
    CHECK(r1_q1->measured_mm == Catch::Approx(1.3).margin(1e-4));
    CHECK(r1_q1->threshold_mm == Catch::Approx(2.7));
    CHECK_THAT(r1_q1->reason, ContainsSubstring("R1.2"));
    CHECK_THAT(r1_q1->reason, ContainsSubstring("Q1.2"));

    // C1.1 left edge at x=24.8, Q1.2 right edge at x=22.5 -> 2.300 mm.
    const auto* c1_q1 = find_pair("C1", "Q1");
    REQUIRE(c1_q1 != nullptr);
    CHECK(c1_q1->primary_pad == "1");
    CHECK(c1_q1->secondary_pad == "2");
    CHECK(c1_q1->measured_mm == Catch::Approx(2.3).margin(1e-4));

    // R3 is on B.Cu so SMD F.Cu Q1.2 does not affect it, while THT solid-pour J1.1 affects B.Cu R4!
    CHECK(find_pair("R3", "Q1") == nullptr);
    CHECK(find_pair("R2", "Q1") == nullptr);
    const auto* r4_j1 = find_pair("R4", "J1");
    REQUIRE(r4_j1 != nullptr);
    CHECK(r4_j1->primary_pad == "2");
    CHECK(r4_j1->secondary_pad == "1");
    CHECK(r4_j1->layer == "B.Cu");
    // R4.2 right edge at 41 + 0.8 + 0.4 = 42.2; J1.1 oval left edge at 45 - 1.5 = 43.5 -> 1.300 mm.
    CHECK(r4_j1->measured_mm == Catch::Approx(1.3).margin(1e-4));

    // Tighter threshold (2.0 mm) drops C1 (2.3 mm) while keeping R1 (1.3 mm) and R4 (1.3 mm).
    AssemblyPlacementAuditOptions opt;
    opt.solder_heat_near_mm = 2.0;
    const auto tight = audit_assembly_placement(pcb, opt);
    CHECK(tight.counts.solder_heat_near == 2);

    // Zero disables solder-heat-near cleanly.
    opt.solder_heat_near_mm = 0.0;
    CHECK(audit_assembly_placement(pcb, opt).counts.solder_heat_near == 0);
}

TEST_CASE("hole-covered emits strictly an assembly-sequence note with exact overhang mm and never refuses",
          "[assembly_placement_audit]") {
    const KiCadPcb pcb = read_kicad_pcb(make_hole_covered_fixture_pcb());
    UnifiedAuditOptions uopt;
    uopt.board_name = "hole_covered_fixture";
    const UnifiedAuditResult ures = run_unified_board_audit(pcb, nullptr, uopt);
    const auto& rep = ures.board_audit.assembly_placement;

    CHECK(rep.counts.solder_heat_near == 0);
    CHECK(rep.counts.hole_covered == 3);
    CHECK_FALSE(ures.pcb_modified);
    CHECK(ures.read_only);
    CHECK(ures.verdict.verdict != BoardVerdict::DrcFailed);

    auto find_hole = [&](std::string_view mod, std::string_view mh) -> const AssemblyPlacementFinding* {
        for (const auto& f : rep.findings) {
            if (f.audit_class == AssemblyAuditClass::HoleCovered &&
                f.primary_ref == mod && f.secondary_ref == mh) {
                return &f;
            }
        }
        return nullptr;
    };

    // MH1 at (30, 30), r=1.6, MOD1 courtyard x in [25, 45], y in [22, 40]:
    // inside by 5.0 mm -> overhang = 1.6 + 5.0 = 6.600 mm, center_distance_mm = 0.0.
    const auto* mod1_mh1 = find_hole("MOD1", "MH1");
    REQUIRE(mod1_mh1 != nullptr);
    CHECK(mod1_mh1->severity == AssemblyAuditSeverity::Note);
    CHECK_FALSE(mod1_mh1->refusal);
    CHECK(mod1_mh1->layer == "F.Cu");
    CHECK(mod1_mh1->measured_mm == Catch::Approx(6.6).margin(1e-4));
    REQUIRE(mod1_mh1->center_distance_mm.has_value());
    CHECK(*mod1_mh1->center_distance_mm == Catch::Approx(0.0).margin(1e-4));
    CHECK_THAT(mod1_mh1->reason, ContainsSubstring("Assembly-sequence note"));
    CHECK_THAT(mod1_mh1->reason, ContainsSubstring("MOD1"));
    CHECK_THAT(mod1_mh1->reason, ContainsSubstring("MH1.1"));

    // MH2 at (24, 30), r=1.6, 1.0 mm outside MOD1 left edge (x=25):
    // overhang = 1.6 - 1.0 = 0.600 mm, center_distance_mm = 1.000 mm.
    const auto* mod1_mh2 = find_hole("MOD1", "MH2");
    REQUIRE(mod1_mh2 != nullptr);
    CHECK(mod1_mh2->severity == AssemblyAuditSeverity::Note);
    CHECK_FALSE(mod1_mh2->refusal);
    CHECK(mod1_mh2->measured_mm == Catch::Approx(0.6).margin(1e-4));
    REQUIRE(mod1_mh2->center_distance_mm.has_value());
    CHECK(*mod1_mh2->center_distance_mm == Catch::Approx(1.0).margin(1e-4));

    // U_SOM on B.Cu uses B.Fab body fallback (65, 40), half-span (6, 5) -> depth 5.0 + 1.6 = 6.600 mm.
    const auto* som_mh4 = find_hole("U_SOM", "MH4");
    REQUIRE(som_mh4 != nullptr);
    CHECK(som_mh4->severity == AssemblyAuditSeverity::Note);
    CHECK_FALSE(som_mh4->refusal);
    CHECK(som_mh4->layer == "B.Cu");
    CHECK(som_mh4->measured_mm == Catch::Approx(6.6).margin(1e-4));

    CHECK(find_hole("MOD1", "MH3") == nullptr);

    // Negative margin requires deeper overlap (> 1.0 mm), filtering out the 0.6 mm MH2 graze.
    AssemblyPlacementAuditOptions opt;
    opt.hole_covered_margin_mm = -1.0;
    CHECK(audit_assembly_placement(pcb, opt).counts.hole_covered == 2);
}

TEST_CASE("hole-head-clear checks stitching vias, non-hole copper, and metric drill scaling",
          "[assembly_placement_audit]") {
    AssemblyPlacementAuditOptions opt;
    std::string metric;
    CHECK(resolve_hole_head_clearance_mm(2.2, "", "", opt, &metric) == Catch::Approx(2.4));
    CHECK(metric == "M2");
    CHECK(resolve_hole_head_clearance_mm(2.7, "", "", opt, &metric) == Catch::Approx(2.85));
    CHECK(metric == "M2.5");
    CHECK(resolve_hole_head_clearance_mm(3.2, "", "", opt, &metric) == Catch::Approx(3.3));
    CHECK(metric == "M3");
    CHECK(resolve_hole_head_clearance_mm(4.3, "", "", opt, &metric) == Catch::Approx(4.2));
    CHECK(metric == "M4");
    CHECK(resolve_hole_head_clearance_mm(5.5, "", "", opt, &metric) == Catch::Approx(5.175));
    CHECK(metric == "M5+");
    CHECK(resolve_hole_head_clearance_mm(0.0, "MountingHole_M2.5", "MH", opt, &metric) == Catch::Approx(2.85));
    CHECK(metric == "M2.5");
    CHECK(resolve_hole_head_clearance_mm(0.0, "MountingHole_M2", "MH", opt, &metric) == Catch::Approx(2.4));
    CHECK(metric == "M2");
    CHECK(resolve_hole_head_clearance_mm(0.0, "MountingHole_M3", "MH", opt, &metric) == Catch::Approx(3.3));
    CHECK(metric == "M3");
    CHECK(resolve_hole_head_clearance_mm(0.0, "MountingHole_M4", "MH", opt, &metric) == Catch::Approx(4.2));
    CHECK(metric == "M4");
    CHECK(resolve_hole_head_clearance_mm(0.0, "CustomHole", "MH1", opt, &metric) == Catch::Approx(3.3));
    CHECK(metric == "default");

    const KiCadPcb pcb = read_kicad_pcb(make_hole_head_clear_fixture_pcb());
    const auto rep = audit_assembly_placement(pcb);

    // Expected findings:
    //  1. Stitching via at (52.5, 50.0) vs H1 (M3, 3.3 mm): center=2.5, edge=2.2
    //  2. Non-hole-net via at (50.0, 53.0) vs H1 (M3, 3.3 mm): center=3.0, edge=2.6
    //  3. Copper pad R10.1 (SIG2) at (52.0, 52.0) vs H1 (M3, 3.3 mm): box [51.5..52.5, 51.5..52.5],
    //     nearest corner (51.5, 51.5) -> dist = sqrt(1.5^2 + 1.5^2) = 2.1213 mm
    //  4. Via at (17.3, 15.0) vs H2 (M2, 2.4 mm): center=2.3, edge=2.0
    // Excluded:
    //  - Buried via (In1.Cu..In2.Cu) at (51.5, 50.0)
    //  - Clear via at (54.0, 50.0), edge=3.7 >= 3.3
    //  - Same-net GND pad R10.2
    REQUIRE(rep.counts.hole_head_clear == 4);

    auto find_kind = [&](std::string_view kind, std::string_view hole) -> const AssemblyPlacementFinding* {
        for (const auto& f : rep.findings) {
            if (f.audit_class == AssemblyAuditClass::HoleHeadClear &&
                f.feature_kind == kind && f.secondary_ref == hole) {
                return &f;
            }
        }
        return nullptr;
    };

    const auto* stitch = find_kind("stitching_via", "H1");
    REQUIRE(stitch != nullptr);
    CHECK(stitch->metric_size == "M3");
    CHECK(stitch->measured_mm == Catch::Approx(2.2).margin(1e-4));
    REQUIRE(stitch->center_distance_mm.has_value());
    CHECK(*stitch->center_distance_mm == Catch::Approx(2.5).margin(1e-4));
    CHECK(stitch->threshold_mm == Catch::Approx(3.3));
    CHECK(stitch->primary_pos_um.x == Catch::Approx(52500.0));
    CHECK(stitch->secondary_pos_um.x == Catch::Approx(50000.0));

    const auto* sig_via = find_kind("via", "H1");
    REQUIRE(sig_via != nullptr);
    CHECK(sig_via->net_name == "SIG1");
    CHECK(sig_via->measured_mm == Catch::Approx(2.6).margin(1e-4));
    REQUIRE(sig_via->center_distance_mm.has_value());
    CHECK(*sig_via->center_distance_mm == Catch::Approx(3.0).margin(1e-4));

    const auto* pad_f = find_kind("copper_pad", "H1");
    REQUIRE(pad_f != nullptr);
    CHECK(pad_f->primary_ref == "R10");
    CHECK(pad_f->primary_pad == "1");
    CHECK(pad_f->measured_mm == Catch::Approx(std::sqrt(1.5 * 1.5 + 1.5 * 1.5)).margin(1e-4));

    const auto* m2_via = find_kind("via", "H2");
    REQUIRE(m2_via != nullptr);
    CHECK(m2_via->metric_size == "M2");
    CHECK(m2_via->threshold_mm == Catch::Approx(2.4));
    CHECK(m2_via->measured_mm == Catch::Approx(2.0).margin(1e-4));

    // Custom override 2.5 mm clears the 2.6 mm SIG1 via while keeping the 2.2 mm stitching via,
    // the 2.1213 mm copper pad, and the 2.0 mm H2 via.
    opt.hole_head_clear_mm = 2.5;
    const auto custom = audit_assembly_placement(pcb, opt);
    CHECK(custom.counts.hole_head_clear == 3);
    for (const auto& f : custom.findings) {
        CHECK(f.metric_size == "custom");
        CHECK(f.threshold_mm == Catch::Approx(2.5));
    }

    // Disabling copper pad check leaves only the 2 vias at 2.5 mm.
    opt.check_copper_features_in_head_clear = false;
    CHECK(audit_assembly_placement(pcb, opt).counts.hole_head_clear == 2);

    // Disabling entire audit returns empty disabled report.
    opt.enabled = false;
    const auto off = audit_assembly_placement(pcb, opt);
    CHECK_FALSE(off.enabled);
    CHECK(off.counts.total() == 0);
}

TEST_CASE("Assembly audit CLI preserves board SHA-256, produces 1t == 4t byte-identical JSON/HTML, and honors overrides",
          "[assembly_placement_audit]") {
    TempDir tmp("cli_ro");
    const auto pcb_path = tmp.at("board.kicad_pcb");
    const std::string combined = make_solder_heat_fixture_pcb();
    write_file_bytes(pcb_path, combined);
    const std::string sha_before = sha256_hex(read_file_bytes(pcb_path));

    const auto json_1t = tmp.at("audit_1t.json");
    const auto html_1t = tmp.at("audit_1t.html");
    const auto json_4t = tmp.at("audit_4t.json");
    const auto html_4t = tmp.at("audit_4t.html");
    const auto json_ov = tmp.at("audit_ov.json");

    std::ostringstream out1, err1, out4, err4, out_ov, err_ov;
    const int rc1 = run_cli({"--pcb-in", pcb_path.string(), "--threads", "1",
                             "--audit-json", json_1t.string(), "--report-html", html_1t.string()},
                            out1, err1);
    const int rc4 = run_cli({"--pcb-in", pcb_path.string(), "--threads", "4",
                             "--audit-json", json_4t.string(), "--report-html", html_4t.string()},
                            out4, err4);
    const int rc_ov = run_cli({"--pcb-in", pcb_path.string(), "--solder-heat-near-mm", "2.0",
                               "--hole-head-clear-mm", "3.0", "--audit-json", json_ov.string()},
                              out_ov, err_ov);

    CHECK(rc1 == rc4);
    CHECK(rc_ov == rc1);

    // Zero board file mutation proved by exact SHA-256 equality.
    const std::string sha_after = sha256_hex(read_file_bytes(pcb_path));
    CHECK(sha_after == sha_before);

    // 1t == 4t byte-identity for both JSON and HTML reports.
    const std::string j1 = read_file_bytes(json_1t);
    const std::string j4 = read_file_bytes(json_4t);
    const std::string h1 = read_file_bytes(html_1t);
    const std::string h4 = read_file_bytes(html_4t);
    CHECK(j1 == j4);
    CHECK(h1 == h4);

    CHECK_THAT(j1, ContainsSubstring("\"assembly_placement\":"));
    CHECK_THAT(j1, ContainsSubstring("\"solder-heat-near\""));
    CHECK_THAT(j1, ContainsSubstring("\"solder_heat_near_mm\":2.7000"));
    CHECK_THAT(j1, ContainsSubstring("\"solder_heat_near\":3"));
    CHECK_THAT(h1, ContainsSubstring("<h2>Assembly placement audit</h2>"));
    CHECK_THAT(h1, ContainsSubstring("solder-heat-near"));
    CHECK_THAT(h1, ContainsSubstring("R1.2"));

    const std::string jov = read_file_bytes(json_ov);
    CHECK_THAT(jov, ContainsSubstring("\"solder_heat_near_mm\":2.0000"));
    CHECK_THAT(jov, ContainsSubstring("\"hole_head_clear_mm\":3.0000"));
    CHECK_THAT(jov, ContainsSubstring("\"solder_heat_near\":2"));

    // Determinism under reversed footprint & via ordering.
    KiCadPcb pcb_rev = read_kicad_pcb(make_hole_head_clear_fixture_pcb());
    const std::string ref_json = format_board_audit_json(audit_board(pcb_rev));
    std::reverse(pcb_rev.footprints.begin(), pcb_rev.footprints.end());
    std::reverse(pcb_rev.vias.begin(), pcb_rev.vias.end());
    CHECK(format_assembly_placement_audit_json(audit_assembly_placement(pcb_rev)) ==
          format_assembly_placement_audit_json(audit_assembly_placement(read_kicad_pcb(make_hole_head_clear_fixture_pcb()))));
    CHECK_THAT(ref_json, ContainsSubstring("\"assembly_placement\":"));
}

TEST_CASE("Edge cases: KiCad 10 tenting lists, via-ring mounting holes, headers, unfilled zones, circular modules, and escaping",
          "[assembly_placement_audit]") {
    const std::string pcb_text = R"((kicad_pcb (version 20240108) (generator "test")
  (layers
    (0 "F.Cu" signal)
    (4 "In1.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
    (47 "F.CrtYd" user)
  )
  (net 0 "")
  (net 1 "GND")
  (net 2 "PWR")
  (net 3 "SIG")
  (gr_rect (start 0 0) (end 100 80) (layer "Edge.Cuts"))

  (footprint "MountingHole:MountingHole_3.2mm_M3_Pad_Via" (layer "F.Cu") (at 20 20)
    (property "Reference" "MH1")
    (property "Value" "M3_Via")
    (pad "1" thru_hole circle (at 0 0) (size 6.0 6.0) (drill 3.2) (layers "*.Cu" "*.Mask") (net 1 "GND"))
    (pad "1" thru_hole circle (at 2.4 0) (size 0.8 0.8) (drill 0.4) (layers "*.Cu" "*.Mask") (net 1 "GND"))
    (pad "1" thru_hole circle (at -2.4 0) (size 0.8 0.8) (drill 0.4) (layers "*.Cu" "*.Mask") (net 1 "GND"))
  )

  (footprint "Connector_PinHeader_2.54mm:PinHeader_2x02_P2.54mm_Vertical" (layer "F.Cu") (at 40 20)
    (property "Reference" "H1")
    (property "Value" "HDR")
    (pad "1" thru_hole circle (at 0 0) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 3 "SIG"))
    (pad "2" thru_hole circle (at 2.54 0) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 1 "GND"))
  )

  (footprint "RF_Module:Circular_Module" (layer "F.Cu") (at 21 20)
    (property "Reference" "MOD_C")
    (property "Value" "Module")
    (fp_circle (center 0 0) (end 8 0) (layer "F.CrtYd"))
    (pad "1" smd rect (at 5 0) (size 1.0 1.0) (layers "F.Cu" "F.Paste" "F.Mask") (net 3 "SIG"))
  )

  (footprint "Power:Custom_Tab" (layer "F.Cu") (at 70 50)
    (property "Reference" "Q2")
    (property "Value" "PWR_TAB")
    (pad "1" smd custom (at 0 0) (size 0 0) (layers "F.Cu" "F.Mask") (net 2 "PWR")
      (primitives (gr_poly (pts (xy -2.5 -2.5) (xy 2.5 -2.5) (xy 2.5 2.5) (xy -2.5 2.5)) (width 0))))
  )

  (footprint "Resistor_SMD:R_0603_1608Metric" (layer "F.Cu") (at 65.5 50)
    (property "Reference" "R9")
    (property "Value" "10k")
    (fp_rect (start -1.4 -0.7) (end 1.4 0.7) (layer "F.CrtYd"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 3 "SIG"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "PWR"))
  )

  (zone (net 2) (net_name "PWR") (layers "F&B.Cu" "*.Inner.Cu") (connect_pads yes (clearance 0.2))
    (polygon (pts (xy 60 40) (xy 80 40) (xy 80 60) (xy 60 60)))
  )

  (via (at 22.0 20.0) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1)
    (tenting (front none) (back yes)))
  (via (at 41.0 20.0) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 3)
    (tenting (front yes) (back none)))
))";

    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    const UnifiedAuditResult ures = run_unified_board_audit(pcb);
    const auto& ap = ures.board_audit.assembly_placement;

    // Only MH1's 3.2 mm main hole counts (not the 0.4 mm via-ring pads, and not header H1!).
    CHECK(ap.counts.hole_covered == 1);
    CHECK(ap.counts.hole_head_clear == 1);  // only the via at (22, 20) near MH1
    CHECK(ap.counts.solder_heat_near == 1); // R9.2 near unfilled-zone custom pad Q2.1
    {
        // Plan item 326: this 5 mm2 pad is only a heat sink when it is in the copper of the zone.
        std::string text = pcb_text;
        const auto replace = [&](const std::string& from, const std::string& to) {
            const auto at = text.find(from);
            REQUIRE(at != std::string::npos);
            text.replace(at, from.size(), to);
        };
        const auto near = [&] {
            return run_unified_board_audit(read_kicad_pcb(text)).board_audit.assembly_placement.counts.solder_heat_near;
        };
        replace("(xy 2.5 -2.5) (xy 2.5 2.5)", "(xy -1.5 -2.5) (xy -1.5 2.5)");
        CHECK(near() == 1);
        const std::string outline = "(polygon (pts (xy 60 40) (xy 80 40) (xy 80 60) (xy 60 60)))";
        replace(outline, outline + "(polygon (pts (xy 61 41) (xy 79 41) (xy 79 59) (xy 61 59)))");
        CHECK(near() == 0);
    }

    // Verify circular courtyard overhang: MH1 at (20,20) r=3.0 (pad size 6.0), MOD_C circle center (21,20) r=8.0:
    // depth = 8.0 - 1.0 = 7.0 -> overhang = 3.0 + 7.0 = 10.0 mm.
    bool saw_mod_c = false;
    for (const auto& f : ap.findings) {
        if (f.audit_class == AssemblyAuditClass::HoleCovered) {
            saw_mod_c = true;
            CHECK(f.primary_ref == "MOD_C");
            CHECK(f.measured_mm == Catch::Approx(10.0).margin(1e-4));
            CHECK(f.severity == AssemblyAuditSeverity::Note);
            CHECK_FALSE(f.refusal);
        }
    }
    CHECK(saw_mod_c);

    // Verify JSON escaping for control chars and NaN numeric safety.
    AssemblyPlacementAuditReport custom_rep;
    custom_rep.options.solder_heat_near_mm = std::numeric_limits<double>::quiet_NaN();
    AssemblyPlacementFinding ef;
    ef.primary_ref = "A\"B\\C\t\n\r\b\f\x01";
    ef.secondary_ref = "MH1";
    ef.measured_mm = std::numeric_limits<double>::infinity();
    ef.threshold_mm = 2.7;
    custom_rep.findings.push_back(ef);
    const std::string escaped_json = format_assembly_placement_audit_json(custom_rep);
    CHECK_THAT(escaped_json, ContainsSubstring("\\\""));
    CHECK_THAT(escaped_json, ContainsSubstring("\\\\"));
    CHECK_THAT(escaped_json, ContainsSubstring("\\t\\n\\r\\b\\f\\u0001"));
    CHECK_THAT(escaped_json, ContainsSubstring("\"measured_mm\":null"));
    CHECK_THAT(escaped_json, ContainsSubstring("\"solder_heat_near_mm\":null"));

    // Verify CLI rejects invalid negative threshold cleanly.
    std::ostringstream out_bad, err_bad;
    CHECK(run_cli({"--pcb-in", "x.kicad_pcb", "--solder-heat-near-mm", "-1"}, out_bad, err_bad) == kExitUsage);
    CHECK(run_cli({"--pcb-in", "x.kicad_pcb", "--hole-head-clear-mm", "-1"}, out_bad, err_bad) == kExitUsage);
    CHECK(run_cli({"--pcb-in", "x.kicad_pcb", "--cap-stress-mm", "-1"}, out_bad, err_bad) == kExitUsage);
    CHECK(run_cli({"--pcb-in", "x.kicad_pcb", "--cap-stress-angle-deg", "-1"}, out_bad, err_bad) == kExitUsage);
    CHECK(run_cli({"--pcb-in", "x.kicad_pcb", "--cap-stress-angle-deg", "95"}, out_bad, err_bad) == kExitUsage);
    CHECK(run_cli({"--pcb-in", "x.kicad_pcb", "--cap-stress-min-size-mm", "-1"}, out_bad, err_bad) == kExitUsage);
}

TEST_CASE("capacitor-stress checks parallel/perpendicular limits, panel profiles, cutting disc, and exclusions",
          "[assembly_placement_audit][capacitor_stress]") {
    const std::string pcb_text = R"((kicad_pcb (version 20240108) (generator "test")
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (44 "Edge.Cuts" user)
    (47 "F.CrtYd" user)
    (49 "F.Fab" user)
  )
  (net 0 "")
  (net 1 "VCC")
  (net 2 "GND")
  (gr_rect (start 0 0) (end 60 45) (layer "Edge.Cuts"))

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 57 10 0)
    (property "Reference" "C_PERP_IN")
    (property "Value" "100n X7R")
    (fp_rect (start -0.8 -0.4) (end 0.8 0.4) (layer "F.Fab"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 57 20 90)
    (property "Reference" "C_PAR_IN")
    (property "Value" "100n")
    (fp_rect (start -0.8 -0.4) (end 0.8 0.4) (layer "F.Fab"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 52 10 0)
    (property "Reference" "C_PERP_OUT")
    (property "Value" "100n")
    (fp_rect (start -0.8 -0.4) (end 0.8 0.4) (layer "F.Fab"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 52 20 90)
    (property "Reference" "C_PAR_OUT")
    (property "Value" "100n")
    (fp_rect (start -0.8 -0.4) (end 0.8 0.4) (layer "F.Fab"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 56.5 28 35)
    (property "Reference" "C_DIAG_55")
    (property "Value" "100n")
    (fp_rect (start -0.8 -0.4) (end 0.8 0.4) (layer "F.Fab"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 56.5 34 55)
    (property "Reference" "C_DIAG_35")
    (property "Value" "100n")
    (fp_rect (start -0.8 -0.4) (end 0.8 0.4) (layer "F.Fab"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Resistor_SMD:R_0603_1608Metric" (layer "F.Cu") (at 58 15 0)
    (property "Reference" "R1")
    (property "Value" "10k")
    (fp_rect (start -0.8 -0.4) (end 0.8 0.4) (layer "F.Fab"))
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:CP_Elec_4x5.4" (layer "F.Cu") (at 57 25 0)
    (property "Reference" "C99")
    (property "Value" "10u Electrolytic")
    (pad "1" smd rect (at -1.5 0) (size 1.0 1.2) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 1.5 0) (size 1.0 1.2) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 57 5 0)
    (attr smd dnp)
    (property "Reference" "C98")
    (property "Value" "100n")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_THT:C_Disc_D5.0mm_W2.5mm_P2.50mm" (layer "F.Cu") (at 57 38 0)
    (property "Reference" "C97")
    (property "Value" "100n")
    (pad "1" thru_hole circle (at -1.25 0) (size 1.4 1.4) (drill 0.8) (layers "*.Cu" "*.Mask") (net 1 "VCC"))
    (pad "2" thru_hole circle (at 1.25 0) (size 1.4 1.4) (drill 0.8) (layers "*.Cu" "*.Mask") (net 2 "GND"))
  )
))";

    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    // 1. Default options (5 mm, >= 45 deg), no panel profile -> board_edge Note only, resistor/elec/DNP/THT excluded.
    const auto rep_default = audit_assembly_placement(pcb);
    CHECK(rep_default.chip_capacitors_checked == 6);
    REQUIRE(rep_default.counts.capacitor_stress == 2);
    CHECK(rep_default.findings[0].audit_class == AssemblyAuditClass::CapacitorStress);
    CHECK(rep_default.findings[0].primary_ref == "C_PERP_IN");
    CHECK(rep_default.findings[0].secondary_ref == "Edge.Cuts");
    CHECK(rep_default.findings[0].severity == AssemblyAuditSeverity::Note);
    CHECK_FALSE(rep_default.findings[0].refusal);
    CHECK(rep_default.findings[0].separation_method == "board_edge");
    CHECK(rep_default.findings[0].direction_rule_applied);
    CHECK(rep_default.findings[0].measured_mm == Catch::Approx(1.8).margin(1e-3));
    REQUIRE(rep_default.findings[0].angle_deg.has_value());
    CHECK(*rep_default.findings[0].angle_deg == Catch::Approx(90.0).margin(0.1));
    REQUIRE(rep_default.findings[0].angle_limit_deg.has_value());
    CHECK(*rep_default.findings[0].angle_limit_deg == Catch::Approx(45.0));
    CHECK_THAT(rep_default.findings[0].limit_source, ContainsSubstring("Knowles"));
    CHECK_THAT(rep_default.findings[0].reason, ContainsSubstring("Note (no panel profile)"));
    CHECK_THAT(rep_default.findings[0].reason, ContainsSubstring("This is a stress risk, not a failure rate."));

    CHECK(rep_default.findings[1].primary_ref == "C_DIAG_55");
    REQUIRE(rep_default.findings[1].angle_deg.has_value());
    CHECK(*rep_default.findings[1].angle_deg == Catch::Approx(55.0).margin(0.2));

    // Unified audit without a panel profile must not fail the board verdict.
    const auto unified_no_panel = run_unified_board_audit(pcb);
    CHECK(unified_no_panel.verdict.verdict != BoardVerdict::DrcFailed);

    // 2. All-angles mode (angle_deg = 0) reports parallel inside limit too, sorted near & perpendicular first.
    AssemblyPlacementAuditOptions all_angles;
    all_angles.cap_stress_angle_deg = 0.0;
    const auto rep_all = audit_assembly_placement(pcb, all_angles);
    REQUIRE(rep_all.counts.capacitor_stress == 4);
    CHECK(rep_all.findings[0].primary_ref == "C_PERP_IN");   // perpendicular, 1.8 mm
    CHECK(rep_all.findings[1].primary_ref == "C_DIAG_55");   // perpendicular (55 deg)
    CHECK(rep_all.findings[2].primary_ref == "C_PAR_IN");    // non-perpendicular, nearer (2.55 mm, 0 deg)
    CHECK(rep_all.findings[3].primary_ref == "C_DIAG_35");   // non-perpendicular, farther (2.76 mm, 35 deg)
    REQUIRE(rep_all.findings[2].angle_deg.has_value());
    CHECK(*rep_all.findings[2].angle_deg == Catch::Approx(0.0).margin(0.1));
    REQUIRE(rep_all.findings[3].angle_deg.has_value());
    CHECK(*rep_all.findings[3].angle_deg == Catch::Approx(35.0).margin(0.2));

    // 3. Panel profile with V-score emits Warning (not Note) on v_score[0].
    PanelProfile vscore_profile;
    vscore_profile.separation = PanelVScore{{{60000, 0, 60000, 40000}}, 350, 800};
    const auto rep_vscore = audit_assembly_placement(pcb, {}, &vscore_profile);
    REQUIRE(rep_vscore.counts.capacitor_stress == 2);
    CHECK(rep_vscore.findings[0].severity == AssemblyAuditSeverity::Warning);
    CHECK(rep_vscore.findings[0].separation_method == "v_score");
    CHECK(rep_vscore.findings[0].secondary_ref == "v_score[0]");
    CHECK(rep_vscore.findings[0].direction_rule_applied);

    // 4. Panel profile with breakaway tabs checks only tab locations.
    PanelProfile tab_profile;
    tab_profile.separation = PanelTabs{{{60000, 8000, 61000, 12000}}, 200, 500};
    const auto rep_tabs = audit_assembly_placement(pcb, {}, &tab_profile);
    REQUIRE(rep_tabs.counts.capacitor_stress == 1);
    CHECK(rep_tabs.findings[0].primary_ref == "C_PERP_IN");
    CHECK(rep_tabs.findings[0].separation_method == "tabs");
    CHECK(rep_tabs.findings[0].secondary_ref == "tab[0]");
    CHECK(rep_tabs.findings[0].severity == AssemblyAuditSeverity::Warning);

    // 5. Panel profile with cutting disc ignores the direction rule (Murata): parallel C_PAR_IN is flagged too!
    PanelProfile disc_profile;
    disc_profile.separation = PanelCuttingDisc{{{60000, 0, 60000, 40000}}, 350, 800};
    const auto rep_disc = audit_assembly_placement(pcb, {}, &disc_profile);
    REQUIRE(rep_disc.counts.capacitor_stress == 4);
    bool saw_par_in = false;
    for (const auto& f : rep_disc.findings) {
        CHECK(f.separation_method == "cutting_disc");
        CHECK(f.secondary_ref == "cutting_disc[0]");
        CHECK(f.severity == AssemblyAuditSeverity::Warning);
        CHECK_FALSE(f.direction_rule_applied);
        CHECK_FALSE(f.angle_limit_deg.has_value());
        CHECK_THAT(f.reason, ContainsSubstring("direction rule is not valid for a cutting disc"));
        CHECK_THAT(f.reason, ContainsSubstring("This is a stress risk, not a failure rate."));
        if (f.primary_ref == "C_PAR_IN") saw_par_in = true;
    }
    CHECK(saw_par_in);
}

TEST_CASE("capacitor-stress handles curved edges and stress-relief slots between part and edge",
          "[assembly_placement_audit][capacitor_stress]") {
    // 1. Curved edge (circular board of radius 20 mm centered at (50, 50)).
    const std::string curved_pcb_text = R"((kicad_pcb (version 20240108) (generator "test")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user) (49 "F.Fab" user))
  (net 0 "") (net 1 "VCC") (net 2 "GND")
  (gr_circle (center 50 50) (end 70 50) (layer "Edge.Cuts"))

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 62.0208 62.0208 -45)
    (property "Reference" "C_RADIAL")
    (property "Value" "100n")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 62.0208 37.9792 -45)
    (property "Reference" "C_TANGENT")
    (property "Value" "100n")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 50 50 0)
    (property "Reference" "C_CENTER")
    (property "Value" "100n")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )
))";
    const KiCadPcb curved_pcb = read_kicad_pcb(curved_pcb_text);
    const auto rep_curved = audit_assembly_placement(curved_pcb);
    CHECK(rep_curved.chip_capacitors_checked == 3);
    REQUIRE(rep_curved.counts.capacitor_stress == 1);
    CHECK(rep_curved.findings[0].primary_ref == "C_RADIAL");
    REQUIRE(rep_curved.findings[0].angle_deg.has_value());
    CHECK(*rep_curved.findings[0].angle_deg == Catch::Approx(90.0).margin(1.0));
    CHECK(rep_curved.findings[0].measured_mm < 3.0);

    AssemblyPlacementAuditOptions curved_all;
    curved_all.cap_stress_angle_deg = 0.0;
    const auto rep_curved_all = audit_assembly_placement(curved_pcb, curved_all);
    REQUIRE(rep_curved_all.counts.capacitor_stress == 2);
    CHECK(rep_curved_all.findings[0].primary_ref == "C_RADIAL");
    CHECK(rep_curved_all.findings[1].primary_ref == "C_TANGENT");
    REQUIRE(rep_curved_all.findings[1].angle_deg.has_value());
    CHECK(*rep_curved_all.findings[1].angle_deg == Catch::Approx(0.0).margin(1.5));

    // 2. Stress-relief slot (interior Edge.Cuts cutout) between part and edge/V-score.
    const std::string slot_pcb_text = R"((kicad_pcb (version 20240108) (generator "test")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user) (49 "F.Fab" user))
  (net 0 "") (net 1 "VCC") (net 2 "GND")
  (gr_rect (start 0 0) (end 60 45) (layer "Edge.Cuts"))
  (gr_rect (start 58.2 14) (end 58.8 26) (layer "Edge.Cuts"))
  (gr_circle (center 58.5 34) (end 58.9 34) (layer "Edge.Cuts"))

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 56.5 20 0)
    (property "Reference" "C_SHIELDED")
    (property "Value" "100n")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 56.5 8 0)
    (property "Reference" "C_UNSHIELDED")
    (property "Value" "100n")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 56.5 34 0)
    (property "Reference" "C_SMALL_HOLE")
    (property "Value" "100n")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )
))";
    const KiCadPcb slot_pcb = read_kicad_pcb(slot_pcb_text);
    const auto rep_slot = audit_assembly_placement(slot_pcb);
    CHECK(rep_slot.chip_capacitors_checked == 3);
    REQUIRE(rep_slot.counts.capacitor_stress == 2);
    // C_SHIELDED is blocked by the 12 mm stress-relief slot; C_UNSHIELDED and C_SMALL_HOLE are exposed.
    bool saw_shielded = false, saw_unshielded = false, saw_small_hole = false;
    for (const auto& f : rep_slot.findings) {
        if (f.primary_ref == "C_SHIELDED") saw_shielded = true;
        if (f.primary_ref == "C_UNSHIELDED") saw_unshielded = true;
        if (f.primary_ref == "C_SMALL_HOLE") saw_small_hole = true;
    }
    CHECK_FALSE(saw_shielded);
    CHECK(saw_unshielded);
    CHECK(saw_small_hole);

    // Same slot shields C_SHIELDED from a V-score panel break line along x=60.
    PanelProfile vp;
    vp.separation = PanelVScore{{{60000, 0, 60000, 40000}}, 350, 800};
    const auto rep_slot_vscore = audit_assembly_placement(slot_pcb, {}, &vp);
    CHECK(rep_slot_vscore.counts.capacitor_stress == 2);
    for (const auto& f : rep_slot_vscore.findings) {
        CHECK(f.primary_ref != "C_SHIELDED");
        CHECK(f.separation_method == "v_score");
    }
}

TEST_CASE("capacitor-stress measures screw holes, connectors, package size filter, and CLI options",
          "[assembly_placement_audit][capacitor_stress]") {
    const std::string pcb_text = R"((kicad_pcb (version 20240108) (generator "test")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user) (47 "F.CrtYd" user) (49 "F.Fab" user))
  (net 0 "") (net 1 "VCC") (net 2 "GND")
  (gr_rect (start 0 0) (end 100 80) (layer "Edge.Cuts"))

  (footprint "MountingHole:MountingHole_3.2mm_M3" (layer "F.Cu") (at 30 40)
    (property "Reference" "MH1")
    (property "Value" "M3")
    (pad "1" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers "*.Cu" "*.Mask"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 35 40 0)
    (property "Reference" "C_SCREW_RAD")
    (property "Value" "100n")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0603_1608Metric" (layer "F.Cu") (at 25 40 90)
    (property "Reference" "C_SCREW_TAN")
    (property "Value" "100n")
    (pad "1" smd rect (at -0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.8 0) (size 0.8 0.9) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical" (layer "F.Cu") (at 70 40)
    (property "Reference" "J1")
    (property "Value" "Conn_01x04")
    (fp_rect (start -1.27 -1.27) (end 1.27 8.89) (layer "F.Fab"))
    (pad "1" thru_hole rect (at 0 0) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 1 "VCC"))
    (pad "2" thru_hole circle (at 0 2.54) (size 1.7 1.7) (drill 1.0) (layers "*.Cu" "*.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_1206_3216Metric" (layer "F.Cu") (at 74.5 40 0)
    (property "Reference" "C_CONN_1206")
    (property "Value" "10u X7R")
    (fp_rect (start -1.6 -0.8) (end 1.6 0.8) (layer "F.Fab"))
    (pad "1" smd rect (at -1.475 0) (size 1.15 1.8) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 1.475 0) (size 1.15 1.8) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )

  (footprint "Capacitor_SMD:C_0402_1005Metric" (layer "F.Cu") (at 65.5 40 0)
    (property "Reference" "C_CONN_0402")
    (property "Value" "100n")
    (fp_rect (start -0.5 -0.25) (end 0.5 0.25) (layer "F.Fab"))
    (pad "1" smd rect (at -0.48 0) (size 0.56 0.62) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "VCC"))
    (pad "2" smd rect (at 0.48 0) (size 0.56 0.62) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "GND"))
  )
))";

    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    const auto rep = audit_assembly_placement(pcb);
    CHECK(rep.chip_capacitors_checked == 4);
    REQUIRE(rep.counts.capacitor_stress == 3);

    bool saw_screw = false, saw_1206 = false, saw_0402 = false;
    for (const auto& f : rep.findings) {
        if (f.audit_class != AssemblyAuditClass::CapacitorStress) continue;
        CHECK(f.severity == AssemblyAuditSeverity::Warning);
        CHECK_THAT(f.reason, ContainsSubstring("This is a stress risk, not a failure rate."));
        if (f.primary_ref == "C_SCREW_RAD") {
            saw_screw = true;
            CHECK(f.feature_kind == "screw_hole");
            CHECK(f.secondary_ref == "MH1");
            REQUIRE(f.angle_deg.has_value());
            CHECK(*f.angle_deg == Catch::Approx(90.0).margin(0.1));
        } else if (f.primary_ref == "C_CONN_1206") {
            saw_1206 = true;
            CHECK(f.feature_kind == "connector");
            CHECK(f.secondary_ref == "J1");
            REQUIRE(f.part_size_mm.has_value());
            CHECK(*f.part_size_mm == Catch::Approx(3.2).margin(0.01));
        } else if (f.primary_ref == "C_CONN_0402") {
            saw_0402 = true;
            CHECK(f.feature_kind == "connector");
            REQUIRE(f.part_size_mm.has_value());
            CHECK(*f.part_size_mm == Catch::Approx(1.0).margin(0.01));
        }
    }
    CHECK(saw_screw);
    CHECK(saw_1206);
    CHECK(saw_0402);

    // CLI options: min-size filter keeps 1206 only; cap-stress-mm 0 disables check.
    TempDir tmp("cap_stress_cli");
    const auto pcb_path = tmp.at("board.kicad_pcb");
    write_file_bytes(pcb_path, pcb_text);
    const std::string sha_before = sha256_hex(read_file_bytes(pcb_path));

    const auto j_size = tmp.at("size.json");
    const auto h_size = tmp.at("size.html");
    const auto j_off = tmp.at("off.json");
    std::ostringstream o1, e1, o2, e2;
    const int rc1 = run_cli({"--pcb-in", pcb_path.string(),
                             "--cap-stress-mm", "6.0",
                             "--cap-stress-angle-deg", "45",
                             "--cap-stress-min-size-mm", "2.0",
                             "--audit-json", j_size.string(),
                             "--report-html", h_size.string()}, o1, e1);
    const int rc2 = run_cli({"--pcb-in", pcb_path.string(),
                             "--cap-stress-mm", "0",
                             "--audit-json", j_off.string()}, o2, e2);
    CHECK(rc1 == 2);  // Unrouted synthetic board -> incomplete, never drc-failed (3) or hard error (1).
    CHECK(rc2 == 2);
    CHECK(sha256_hex(read_file_bytes(pcb_path)) == sha_before);

    const std::string js = read_file_bytes(j_size);
    const std::string hs = read_file_bytes(h_size);
    const std::string jo = read_file_bytes(j_off);
    CHECK_THAT(js, ContainsSubstring("\"capacitor_stress\":1"));
    CHECK_THAT(js, ContainsSubstring("\"chip_capacitors_checked\": 1"));
    CHECK_THAT(js, ContainsSubstring("\"C_CONN_1206\""));
    CHECK_THAT(js, ContainsSubstring("\"cap_stress_mm\":6.0000"));
    CHECK_THAT(js, ContainsSubstring("\"cap_stress_angle_deg\":45.00"));
    CHECK_THAT(js, ContainsSubstring("\"cap_stress_min_size_mm\":2.0000"));
    CHECK_THAT(js, ContainsSubstring("This is a stress risk, not a failure rate."));
    CHECK_THAT(hs, ContainsSubstring("capacitor-stress=<strong>1</strong>"));
    CHECK_THAT(hs, ContainsSubstring("stress risk, not a failure rate"));
    CHECK_THAT(jo, ContainsSubstring("\"capacitor_stress\":0"));
}
