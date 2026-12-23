// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board.hpp"
#include "kr/cli.hpp"
#include "kr/dru_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/widen_kept.hpp"
#include "existing.hpp"
#include "route_checks.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace {

using namespace kr;
namespace fs = std::filesystem;

int run_cmd_quiet(const std::string& cmd) {
#ifdef _WIN32
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::string mutable_cmd = cmd;
    if (!CreateProcessA(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                        &pi)) {
        return -1;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return static_cast<int>(code);
#else
    return std::system(cmd.c_str());
#endif
}

std::string find_kicad_cli() {
    const char* cands[] = {
#ifdef _WIN32
        "C:/Program Files/KiCad/10.0/bin/kicad-cli.exe",
#else
        "/usr/bin/kicad-cli",
        "/usr/local/bin/kicad-cli",
#endif
    };
    for (const char* p : cands) {
        std::error_code ec;
        if (fs::exists(p, ec)) return p;
    }
    return {};
}

bool require_live_kicad() {
#ifdef _WIN32
    char buf[16]{};
    const DWORD n = GetEnvironmentVariableA("KR_REQUIRE_LIVE", buf, static_cast<DWORD>(sizeof(buf)));
    return n > 0 && buf[0] == '1';
#else
    const char* v = std::getenv("KR_REQUIRE_LIVE");
    return v != nullptr && v[0] == '1';
#endif
}

struct TwentySegFixture {
    std::string dsn_text;
    std::string pcb_text;
    std::string pro_text;
    std::set<int> blocked_indices;
};

// Build a deterministic 2-layer board with 20 kept segments on PWR (each 2.0 mm long, 200 um wide).
// Exactly 8 segments are tightly constrained at 200 um (clearance 200 um + 10 um margin = 210 um):
//   - indices 1, 3, 5, 7: foreign SMD pads (BLK0..BLK3)
//   - indices 10, 12: foreign kept tracks (SIG_A, SIG_B) joining their own pad pairs
//   - indices 15, 17: track-forbid keepout rule areas on F.Cu
// The remaining 12 segments have ample clearance to widen in place to 500 um without moving any endpoint.
TwentySegFixture make_twenty_seg_fixture() {
    TwentySegFixture fx;
    fx.blocked_indices = {1, 3, 5, 7, 10, 12, 15, 17};

    // Coordinate conventions:
    // Board / DSN (Y-up): outline [0..46000] x [-12000..0], PWR chain at y = -6000, x = 3000 + k*2000.
    // KiCad PCB (Y-down): outline [0..46] x [0..12] mm, PWR chain at y = 6.0 mm, x = 3.0 + k*2.0 mm.
    // Blocker edge is placed at 310 um from PWR centerline (y_dsn = -5690, y_kicad = 5.690 mm):
    //   gap at w = 200 um (hw = 100 um) is 210 um (passes 200 + 10 um margin and KiCad 200 um DRC),
    //   gap at w > 200 um is < 210 um (strictly blocked from widening).
    // Adjacent segments end 800 um horizontally away, so they easily fit w = 500 um (hw = 250 um).

    std::ostringstream dsn;
    dsn << "(pcb twenty_seg.dsn\n"
        << "  (parser (string_quote \") (space_in_quoted_tokens on) (host_cad \"KiCad\") (host_version \"10.0.9\"))\n"
        << "  (resolution um 10)\n"
        << "  (unit um)\n"
        << "  (structure\n"
        << "    (layer F.Cu (type signal))\n"
        << "    (layer B.Cu (type signal))\n"
        << "    (boundary (path pcb 0  0 0  46000 0  46000 -12000  0 -12000  0 0))\n";
    for (int idx : {15, 17}) {
        const long long xm = 3000 + idx * 2000 + 1000;
        dsn << "    (wire_keepout (polygon F.Cu 0  "
            << (xm - 200) << " -5690  " << (xm + 200) << " -5690  "
            << (xm + 200) << " -5290  " << (xm - 200) << " -5290))\n";
    }
    dsn << "    (via \"Via[0-1]_600:300_um\")\n"
        << "    (rule (width 200) (clearance 200))\n"
        << "  )\n"
        << "  (placement\n"
        << "    (component \"PAD_PWR\"\n"
        << "      (place J1 3000 -6000 front 0)\n"
        << "      (place J2 43000 -6000 front 0)\n"
        << "    )\n"
        << "    (component \"PAD_BLK\"\n";
    const int pad_blk_seg[4] = {1, 3, 5, 7};
    for (int i = 0; i < 4; ++i) {
        const long long xm = 3000 + pad_blk_seg[i] * 2000 + 1000;
        dsn << "      (place B" << i << " " << xm << " -5490 front 0)\n";
    }
    // Two pads per foreign track blocker (SIG_A at seg 10, SIG_B at seg 12), placed at y_dsn = -4500
    // with an inverted-U trace dropping down to y_dsn = -5590 so the foreign track is the tightest blocker.
    for (int i = 0; i < 2; ++i) {
        const int seg_k = (i == 0) ? 10 : 12;
        const long long xm = 3000 + seg_k * 2000 + 1000;
        dsn << "      (place S" << i << "A " << (xm - 200) << " -4500 front 0)\n";
        dsn << "      (place S" << i << "B " << (xm + 200) << " -4500 front 0)\n";
    }
    dsn << "    )\n"
        << "  )\n"
        << "  (library\n"
        << "    (image \"PAD_PWR\" (pin \"SMD_1000\" 1 0 0))\n"
        << "    (image \"PAD_BLK\" (pin \"SMD_400\" 1 0 0))\n"
        << "    (padstack \"SMD_1000\" (shape (rect F.Cu -500 -500 500 500)) (attach off))\n"
        << "    (padstack \"SMD_400\" (shape (rect F.Cu -200 -200 200 200)) (attach off))\n"
        << "    (padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 600 0 0)) (shape (circle B.Cu 600 0 0)) (attach off))\n"
        << "  )\n"
        << "  (network\n"
        << "    (net PWR (pins J1-1 J2-1))\n"
        << "    (net BLK0 (pins B0-1))\n"
        << "    (net BLK1 (pins B1-1))\n"
        << "    (net BLK2 (pins B2-1))\n"
        << "    (net BLK3 (pins B3-1))\n"
        << "    (net SIG_A (pins S0A-1 S0B-1))\n"
        << "    (net SIG_B (pins S1A-1 S1B-1))\n"
        << "    (class kicad_default \"\" PWR BLK0 BLK1 BLK2 BLK3 SIG_A SIG_B\n"
        << "      (circuit (use_via \"Via[0-1]_600:300_um\"))\n"
        << "      (rule (width 200) (clearance 200))\n"
        << "    )\n"
        << "  )\n"
        << "  (wiring\n";
    for (int k = 0; k < 20; ++k) {
        const long long x0 = 3000 + k * 2000;
        const long long x1 = 3000 + (k + 1) * 2000;
        dsn << "    (wire (path F.Cu 200  " << x0 << " -6000  " << x1 << " -6000) (net PWR) (type protect))\n";
    }
    for (int i = 0; i < 2; ++i) {
        const int seg_k = (i == 0) ? 10 : 12;
        const std::string net_name = (i == 0) ? "SIG_A" : "SIG_B";
        const long long xm = 3000 + seg_k * 2000 + 1000;
        dsn << "    (wire (path F.Cu 200  " << (xm - 200) << " -4500  " << (xm - 200) << " -5590  "
            << (xm + 200) << " -5590  " << (xm + 200) << " -4500) (net " << net_name << ") (type protect))\n";
    }
    dsn << "  )\n)\n";
    fx.dsn_text = dsn.str();

    // Matching native KiCad 10 .kicad_pcb (millimetres, Y-down: y_mm = -y_dsn_um / 1000).
    std::ostringstream pcb;
    pcb << std::fixed << std::setprecision(4);
    pcb << "(kicad_pcb (version 20241229) (generator \"hyperroute_test\") (generator_version \"10.0\")\n"
        << "  (general (thickness 1.6) (legacy_teardrops no))\n"
        << "  (paper \"A4\")\n"
        << "  (layers\n"
        << "    (0 \"F.Cu\" signal)\n"
        << "    (2 \"B.Cu\" signal)\n"
        << "    (25 \"Edge.Cuts\" user)\n"
        << "  )\n"
        << "  (setup (pad_to_mask_clearance 0))\n"
        << "  (net 0 \"\")\n"
        << "  (net 1 \"PWR\")\n"
        << "  (net 2 \"BLK0\")\n"
        << "  (net 3 \"BLK1\")\n"
        << "  (net 4 \"BLK2\")\n"
        << "  (net 5 \"BLK3\")\n"
        << "  (net 6 \"SIG_A\")\n"
        << "  (net 7 \"SIG_B\")\n"
        << "  (gr_rect (start 0 0) (end 46 12) (stroke (width 0.1) (type solid)) (fill none) (layer \"Edge.Cuts\") (uuid \"00000000-0000-4000-8000-000000000001\"))\n";

    auto emit_fp = [&](const std::string& ref, double x_mm, double y_mm, double sz_mm, int net_id,
                       const std::string& net_name, int uid) {
        pcb << "  (footprint \"Test:Pad\" (layer \"F.Cu\") (uuid \"00000000-0000-4000-8000-0000000001"
            << std::setw(2) << std::setfill('0') << uid << "\") (at " << x_mm << " " << y_mm << ")\n"
            << "    (property \"Reference\" \"" << ref << "\" (at 0 -1.5) (layer \"F.SilkS\") (hide yes) (uuid \"00000000-0000-4000-8000-0000000002"
            << std::setw(2) << std::setfill('0') << uid << "\"))\n"
            << "    (property \"Value\" \"PAD\" (at 0 1.5) (layer \"F.Fab\") (hide yes) (uuid \"00000000-0000-4000-8000-0000000003"
            << std::setw(2) << std::setfill('0') << uid << "\"))\n"
            << "    (pad \"1\" smd rect (at 0 0) (size " << sz_mm << " " << sz_mm
            << ") (layers \"F.Cu\") (net " << net_id << " \"" << net_name << "\") (uuid \"00000000-0000-4000-8000-0000000004"
            << std::setw(2) << std::setfill('0') << uid << "\"))\n"
            << "  )\n";
    };
    emit_fp("J1", 3.0, 6.0, 1.0, 1, "PWR", 1);
    emit_fp("J2", 43.0, 6.0, 1.0, 1, "PWR", 2);
    for (int i = 0; i < 4; ++i) {
        const double xm = 3.0 + pad_blk_seg[i] * 2.0 + 1.0;
        emit_fp("B" + std::to_string(i), xm, 5.49, 0.4, 2 + i, "BLK" + std::to_string(i), 10 + i);
    }
    for (int i = 0; i < 2; ++i) {
        const int seg_k = (i == 0) ? 10 : 12;
        const double xm = 3.0 + seg_k * 2.0 + 1.0;
        const std::string nm = (i == 0) ? "SIG_A" : "SIG_B";
        emit_fp("S" + std::to_string(i) + "A", xm - 0.2, 4.5, 0.4, 6 + i, nm, 20 + i * 2);
        emit_fp("S" + std::to_string(i) + "B", xm + 0.2, 4.5, 0.4, 6 + i, nm, 21 + i * 2);
    }
    for (int k = 0; k < 20; ++k) {
        const double x0 = 3.0 + k * 2.0;
        const double x1 = 3.0 + (k + 1) * 2.0;
        pcb << "  (segment (start " << x0 << " 6.0) (end " << x1 << " 6.0) (width 0.2) (layer \"F.Cu\") (net 1) (uuid \"00000000-0000-4000-8000-0000000005"
            << std::setw(2) << std::setfill('0') << k << "\"))\n";
    }
    for (int i = 0; i < 2; ++i) {
        const int seg_k = (i == 0) ? 10 : 12;
        const double xm = 3.0 + seg_k * 2.0 + 1.0;
        const int nid = 6 + i;
        pcb << "  (segment (start " << (xm - 0.2) << " 4.5) (end " << (xm - 0.2) << " 5.59) (width 0.2) (layer \"F.Cu\") (net " << nid
            << ") (uuid \"00000000-0000-4000-8000-0000000006" << (i * 3 + 0) << "\"))\n"
            << "  (segment (start " << (xm - 0.2) << " 5.59) (end " << (xm + 0.2) << " 5.59) (width 0.2) (layer \"F.Cu\") (net " << nid
            << ") (uuid \"00000000-0000-4000-8000-0000000006" << (i * 3 + 1) << "\"))\n"
            << "  (segment (start " << (xm + 0.2) << " 5.59) (end " << (xm + 0.2) << " 4.5) (width 0.2) (layer \"F.Cu\") (net " << nid
            << ") (uuid \"00000000-0000-4000-8000-0000000006" << (i * 3 + 2) << "\"))\n";
    }
    int koid = 0;
    for (int idx : {15, 17}) {
        const double xm = 3.0 + idx * 2.0 + 1.0;
        pcb << "  (zone (net 0) (net_name \"\") (layer \"F.Cu\") (uuid \"00000000-0000-4000-8000-00000000070" << koid++ << "\")\n"
            << "    (hatch edge 0.5)\n"
            << "    (keepout (tracks not_allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
            << "    (polygon (pts (xy " << (xm - 0.2) << " 5.69) (xy " << (xm + 0.2) << " 5.69) (xy " << (xm + 0.2)
            << " 5.29) (xy " << (xm - 0.2) << " 5.29)))\n"
            << "  )\n";
    }
    pcb << ")\n";
    fx.pcb_text = pcb.str();

    fx.pro_text =
        "{\"board\":{\"design_settings\":{\"rules\":{"
        "\"min_track_width\":0.15,"
        "\"min_clearance\":0.2,"
        "\"min_copper_edge_clearance\":0.5,"
        "\"min_hole_clearance\":0.25,"
        "\"min_hole_to_hole\":0.25"
        "}}}}\n";
    return fx;
}

Board make_simple_board() {
    Board b;
    b.name = "simple_widen";
    b.resolution_unit = "um";
    b.resolution_value = 10;
    b.default_width = 200.0;
    b.default_clearance = 200.0;
    b.layers = {{"F.Cu", true}, {"B.Cu", true}};
    b.boundaries = {{{0, 0}, {30000, 0}, {30000, 20000}, {0, 20000}}};
    ViaPadstack vp;
    vp.name = "Via[0-1]_600:300_um";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = 0;
    vp.bot = 1;
    vp.kind = ViaKind::Through;
    b.vias.push_back(vp);
    return b;
}

int add_net(Board& b, const std::string& name, double w = 200.0, double c = 200.0) {
    const int id = static_cast<int>(b.nets.size());
    Net n;
    n.name = name;
    n.width = w;
    n.clearance = c;
    n.via = 0;
    b.nets.push_back(std::move(n));
    return id;
}

void add_smd_pad(Board& b, int net, const std::string& ref, const std::string& pin, int layer, Vec2 pos, double half) {
    const int pid = static_cast<int>(b.pads.size());
    Pad p;
    p.ref = ref;
    p.pin = pin;
    p.net = net;
    p.pos = pos;
    p.copper.push_back({layer, Shape::rect(pos.x - half, pos.y - half, pos.x + half, pos.y + half)});
    b.pads.push_back(std::move(p));
    if (net >= 0) b.nets[static_cast<std::size_t>(net)].pads.push_back(pid);
}

std::string read_file_bytes(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string extract_json_field_object(const std::string& json, const std::string& key) {
    const std::string needle = "\"" + key + "\": ";
    const std::size_t pos = json.find(needle);
    if (pos == std::string::npos) return {};
    std::size_t i = pos + needle.size();
    while (i < json.size() && json[i] != '{') ++i;
    if (i >= json.size()) return {};
    int depth = 0;
    bool in_str = false;
    bool esc = false;
    const std::size_t start = i;
    for (; i < json.size(); ++i) {
        const char ch = json[i];
        if (in_str) {
            if (esc) esc = false;
            else if (ch == '\\') esc = true;
            else if (ch == '"') in_str = false;
        } else {
            if (ch == '"') in_str = true;
            else if (ch == '{') ++depth;
            else if (ch == '}') {
                if (--depth == 0) return json.substr(start, i - start + 1);
            }
        }
    }
    return {};
}

}  // namespace

TEST_CASE("parse_widen_kept_spec validates NET=UM syntax", "[widen_kept]") {
    WidenKeptTarget t;
    std::string err;

    REQUIRE(parse_widen_kept_spec("PWR=500", t, err));
    CHECK(t.net == "PWR");
    CHECK(t.target_width_um == Catch::Approx(500.0));

    REQUIRE(parse_widen_kept_spec("NET=WITH=EQ=375.5", t, err));
    CHECK(t.net == "NET=WITH=EQ");
    CHECK(t.target_width_um == Catch::Approx(375.5));

    for (const char* bad : {"", "PWR", "=500", "   =500", "PWR=", "PWR=0", "PWR=-10", "PWR=abc",
                            "PWR=500um", "PWR= 500", "PWR=nan", "PWR=inf", "PWR=1e99"}) {
        CHECK_FALSE(parse_widen_kept_spec(bad, t, err));
        CHECK_FALSE(err.empty());
    }
}

TEST_CASE("CLI rejects invalid --widen-kept arguments", "[widen_kept][cli]") {
    std::ostringstream out, err;
    CHECK(run_cli({"--widen-kept"}, out, err) == 64);
    CHECK(err.str().find("--widen-kept") != std::string::npos);

    out.str("");
    err.str("");
    CHECK(run_cli({"--widen-kept", "PWR=0", "--input", "a.dsn", "--output", "b.ses"}, out, err) == 64);
    CHECK(err.str().find("--widen-kept") != std::string::npos);

    out.str("");
    err.str("");
    CHECK(run_cli({"--widen-kept", "NOEQUALS", "--input", "a.dsn", "--output", "b.ses"}, out, err) == 64);
    CHECK(err.str().find("--widen-kept") != std::string::npos);
}

TEST_CASE("20-segment fixture widens strictly 12/20 kept segments, stays deterministic 1t==4t, and passes KiCad DRC",
          "[widen_kept][router]") {
    const TwentySegFixture fx = make_twenty_seg_fixture();
    const Board b = read_dsn(fx.dsn_text);
    REQUIRE(b.fixed_wires.size() == 22);

    // 1. Direct router API check (default off vs --widen-kept PWR=500).
    RouterOptions opt_off;
    opt_off.threads = 1;
    const RouteResult res_off = route_board(b, opt_off);
    CHECK_FALSE(res_off.widen_kept.enabled);
    CHECK(res_off.fixed_wire_removed.empty());
    CHECK(verify_routes(b, res_off, opt_off).empty());
    CHECK(krtest::copper_connected(b, res_off, 0, true));

    RouterOptions opt_on = opt_off;
    opt_on.widen_kept = {{"PWR", 500.0}};
    const RouteResult res_on = route_board(b, opt_on);
    REQUIRE(res_on.widen_kept.enabled);
    CHECK(res_on.widen_kept.gate_accepted);
    CHECK_FALSE(res_on.widen_kept.gate_rolled_back);
    CHECK(res_on.widen_kept.segments_examined == 20);
    CHECK(res_on.widen_kept.segments_widened == 12);
    CHECK(res_on.widen_kept.segments_reached_target == 12);
    CHECK(res_on.widen_kept.segments_partial_widened == 0);
    CHECK(res_on.widen_kept.segments_rolled_back == 8);
    CHECK(res_on.widen_kept.remaining_thin_run_count == 8);
    REQUIRE(res_on.widen_kept.nets.size() == 1);
    const WidenKeptNetReport& nr = res_on.widen_kept.nets[0];
    CHECK(nr.net == "PWR");
    CHECK(nr.found);
    CHECK(nr.min_width_before_um == Catch::Approx(200.0));
    CHECK(nr.min_width_after_um == Catch::Approx(200.0));
    CHECK(nr.weighted_width_before_um == Catch::Approx(200.0));
    CHECK(nr.weighted_width_after_um == Catch::Approx(380.0));

    // Verify every single remaining thin run matches one of the 8 blocked segments with exact coordinates and layer.
    REQUIRE(res_on.widen_kept.thin_runs.size() == 8);
    std::set<int> reported_blocked;
    for (const WidenKeptThinRun& tr : res_on.widen_kept.thin_runs) {
        CHECK(tr.net == "PWR");
        CHECK(tr.layer == 0);
        CHECK(tr.layer_name == "F.Cu");
        CHECK(tr.kept_copper);
        CHECK(tr.actual_width_um == Catch::Approx(200.0));
        CHECK(tr.target_width_um == Catch::Approx(500.0));
        CHECK(tr.shortfall_um == Catch::Approx(300.0));
        CHECK(tr.start_um.y == Catch::Approx(-6000.0));
        CHECK(tr.end_um.y == Catch::Approx(-6000.0));
        CHECK(tr.end_um.x - tr.start_um.x == Catch::Approx(2000.0));
        const int seg_k = static_cast<int>(std::llround((tr.start_um.x - 3000.0) / 2000.0));
        reported_blocked.insert(seg_k);
        if (seg_k == 1 || seg_k == 3 || seg_k == 5 || seg_k == 7) {
            CHECK(tr.blocker.find("pad (net BLK") != std::string::npos);
        } else if (seg_k == 10 || seg_k == 12) {
            CHECK(tr.blocker.find("fixed copper (net SIG_") != std::string::npos);
        } else {
            CHECK(tr.blocker.find("wire keepout") != std::string::npos);
        }
    }
    CHECK(reported_blocked == fx.blocked_indices);

    // Verify exact endpoints preserved and widths updated strictly on the 12 unblocked segments.
    const Board written = detail::board_as_written(b, res_on);
    int widened_count = 0;
    int kept_thin_count = 0;
    for (const FixedWire& fw : written.fixed_wires) {
        if (fw.net != 0) continue;
        REQUIRE(fw.pts.size() == 2);
        CHECK(fw.layer == 0);
        CHECK(fw.pts[0].y == Catch::Approx(-6000.0));
        CHECK(fw.pts[1].y == Catch::Approx(-6000.0));
        const int seg_k = static_cast<int>(std::llround((fw.pts[0].x - 3000.0) / 2000.0));
        CHECK(fw.pts[0].x == Catch::Approx(3000.0 + seg_k * 2000.0));
        CHECK(fw.pts[1].x == Catch::Approx(3000.0 + (seg_k + 1) * 2000.0));
        if (fx.blocked_indices.count(seg_k) > 0) {
            CHECK(fw.width == Catch::Approx(200.0));
            ++kept_thin_count;
        } else {
            CHECK(fw.width == Catch::Approx(500.0));
            ++widened_count;
        }
    }
    CHECK(widened_count == 12);
    CHECK(kept_thin_count == 8);
    CHECK(verify_routes(b, res_on, opt_on).empty());
    CHECK(krtest::copper_connected(b, res_on, 0, true));

    // 2. End-to-end CLI check: 1t == 4t byte-identical .ses, .kicad_pcb, and widen_kept JSON report.
    const fs::path tmp = fs::temp_directory_path() / "hr_test_widen_kept_20seg";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);

    const fs::path dsn_path = tmp / "twenty_seg.dsn";
    const fs::path pcb_in_path = tmp / "twenty_seg.kicad_pcb";
    const fs::path pro_in_path = tmp / "twenty_seg.kicad_pro";
    {
        std::ofstream(dsn_path, std::ios::binary) << fx.dsn_text;
        std::ofstream(pcb_in_path, std::ios::binary) << fx.pcb_text;
        std::ofstream(pro_in_path, std::ios::binary) << fx.pro_text;
    }

    auto run_once = [&](const std::string& tag, int threads) {
        const fs::path sub = tmp / tag;
        fs::create_directories(sub, ec);
        const fs::path ses_out = sub / "out.ses";
        const fs::path pcb_out = sub / "out.kicad_pcb";
        const fs::path pro_out = sub / "out.kicad_pro";
        const fs::path rep_out = sub / "rep.json";
        std::ofstream(pro_out, std::ios::binary) << fx.pro_text;
        std::ostringstream out, err;
        const int rc = run_cli(
            {"--input", dsn_path.string(), "--pcb-in", pcb_in_path.string(),
             "--output", ses_out.string(), "--pcb-out", pcb_out.string(),
             "--report", rep_out.string(), "--widen-kept", "PWR=500",
             "--threads", std::to_string(threads)},
            out, err);
        INFO(err.str());
        REQUIRE(rc == 0);
        return std::tuple<std::string, std::string, std::string, fs::path>{
            read_file_bytes(ses_out), read_file_bytes(pcb_out), read_file_bytes(rep_out), pcb_out};
    };

    const auto [ses_1t, pcb_1t, rep_1t, pcb_1t_path] = run_once("1t", 1);
    const auto [ses_4t, pcb_4t, rep_4t, pcb_4t_path] = run_once("4t", 4);
    (void)pcb_4t_path;
    CHECK(ses_1t == ses_4t);
    CHECK(pcb_1t == pcb_4t);
    const std::string wk_json_1t = extract_json_field_object(rep_1t, "widen_kept");
    const std::string wk_json_4t = extract_json_field_object(rep_4t, "widen_kept");
    REQUIRE_FALSE(wk_json_1t.empty());
    CHECK(wk_json_1t == wk_json_4t);
    CHECK(wk_json_1t.find("\"segments_widened\": 12") != std::string::npos);
    CHECK(wk_json_1t.find("\"remaining_thin_run_count\": 8") != std::string::npos);

    // Check default CLI run omits widen_kept from report JSON and preserves .ses unchanged.
    {
        const fs::path ses_def = tmp / "out_def.ses";
        const fs::path rep_def = tmp / "rep_def.json";
        std::ostringstream out, err;
        REQUIRE(run_cli({"--input", dsn_path.string(), "--output", ses_def.string(),
                         "--report", rep_def.string(), "--threads", "1"},
                        out, err) == 0);
        CHECK(read_file_bytes(rep_def).find("\"widen_kept\"") == std::string::npos);
    }

    // Parse written native .kicad_pcb and verify strictly 12 widened + 8 thin PWR segments with original endpoints.
    const KiCadPcb out_pcb = read_kicad_pcb(pcb_1t);
    int pcb_wide = 0;
    int pcb_thin = 0;
    for (const KiCadSegment& ks : out_pcb.segments) {
        if (ks.net_name != "PWR") continue;
        CHECK(ks.layer == "F.Cu");
        CHECK(ks.start_um.y == Catch::Approx(6000.0));
        CHECK(ks.end_um.y == Catch::Approx(6000.0));
        const double xmin = std::min(ks.start_um.x, ks.end_um.x);
        const int seg_k = static_cast<int>(std::llround((xmin - 3000.0) / 2000.0));
        if (fx.blocked_indices.count(seg_k) > 0) {
            CHECK(ks.width_um == Catch::Approx(200.0));
            ++pcb_thin;
        } else {
            CHECK(ks.width_um == Catch::Approx(500.0));
            ++pcb_wide;
        }
    }
    CHECK(pcb_wide == 12);
    CHECK(pcb_thin == 8);

    // 3. Live KiCad 10.0.9 DRC check on the widened .kicad_pcb (0 violations, 0 unconnected).
    const std::string kicad_cli = find_kicad_cli();
    if (kicad_cli.empty()) {
        if (require_live_kicad()) {
            FAIL("KR_REQUIRE_LIVE=1 but kicad-cli was not found");
        }
    } else {
        const fs::path drc_json = tmp / "drc.json";
        const std::string cmd =
            "\"" + kicad_cli + "\" pcb drc --all-track-errors --severity-error --format json --output \"" +
            drc_json.string() + "\" \"" + pcb_1t_path.string() + "\"";
        const int rc = run_cmd_quiet(cmd);
        CHECK(rc == 0);
        const std::string drc = read_file_bytes(drc_json);
        INFO(drc);
        CHECK(drc.find("\"violations\": []") != std::string::npos);
        CHECK(drc.find("\"unconnected_items\": []") != std::string::npos);
    }

    fs::remove_all(tmp, ec);
}

TEST_CASE("Intermediate legal stepped widening, routed copper widening, and mutual multi-target clearance",
          "[widen_kept]") {
    Board b = make_simple_board();
    const int n1 = add_net(b, "VBUS", 200.0, 200.0);
    const int n2 = add_net(b, "AUX", 200.0, 200.0);
    const int nblk = add_net(b, "BLK", 200.0, 200.0);
    add_smd_pad(b, n1, "U1", "1", 0, {4000, 10000}, 150);
    add_smd_pad(b, n1, "U2", "1", 0, {16000, 10000}, 150);
    add_smd_pad(b, n2, "U3", "1", 0, {4000, 10660}, 150);
    add_smd_pad(b, n2, "U4", "1", 0, {16000, 10660}, 150);
    // Obstacle pad below VBUS middle: bottom edge at y = 9400 -> distance from y = 10000 is 400 um!
    // Wait: pad centered at (10000, 9400) with half = 200 -> top edge at y = 9600, distance from 10000 is 400.0 um.
    // With clearance 200 + 10 margin = 210 um, max half-width = 400 - 210 = 190 um -> max legal width = 380.0 um!
    add_smd_pad(b, nblk, "U5", "1", 0, {10000, 9400}, 200);

    // Put VBUS as a multi-segment kept polyline (3 segments: clear, constrained to 380, clear).
    b.fixed_wires.push_back({n1, 0, 200.0, {{4000, 10000}, {8000, 10000}, {12000, 10000}, {16000, 10000}}});
    // Put AUX as a routed wire parallel to VBUS at y = 10660 (gap between centerlines = 660 um):
    // If VBUS widens to 500 um (hw = 250) on segments 0 and 2, remaining gap to AUX centerline is 410 um;
    // against kept copper (margin 210 um), AUX max hw = 410 - 210 = 200 um -> max legal width = 400 um!
    RouteResult res;
    res.nets.resize(b.nets.size());
    res.nets[static_cast<std::size_t>(n1)].connections = 1;
    res.nets[static_cast<std::size_t>(n1)].connections_routed = 1;
    res.nets[static_cast<std::size_t>(n1)].connections_existing = 1;
    res.nets[static_cast<std::size_t>(n2)].connections = 1;
    res.nets[static_cast<std::size_t>(n2)].connections_routed = 1;
    res.nets[static_cast<std::size_t>(n2)].wires.push_back(
        {0, 200.0, {{4000, 10660}, {8000, 10660}, {12000, 10660}, {16000, 10660}}});

    RouterOptions opt;
    opt.widen_kept = {{"VBUS", 500.0}, {"VBUS", 600.0}, {"AUX", 600.0}};  // duplicate VBUS merges to 600
    WidenKeptOptions wopt;
    wopt.targets = opt.widen_kept;
    wopt.step_um = 1.0;

    const WidenKeptReport rep = widen_kept_copper(b, res, opt, wopt);
    REQUIRE(rep.enabled);
    CHECK(rep.gate_accepted);
    CHECK_FALSE(rep.gate_rolled_back);
    REQUIRE(rep.nets.size() == 2);

    // VBUS middle segment reached intermediate width 380 um; outer segments reached <= 500/600 constrained by AUX.
    CHECK(rep.nets[0].net == "VBUS");
    CHECK(rep.nets[0].target_width_um == Catch::Approx(600.0));
    CHECK(rep.nets[0].segments_widened == 3);
    CHECK(rep.nets[0].segments_partial_widened >= 1);
    CHECK(rep.nets[0].min_width_before_um == Catch::Approx(200.0));
    CHECK(rep.nets[0].min_width_after_um == Catch::Approx(380.0));

    // AUX must respect VBUS's widened copper so verify_routes() has 0 violations!
    CHECK(verify_routes(b, res, opt).empty());
    CHECK(krtest::copper_connected(b, res, n1, true));
    CHECK(krtest::copper_connected(b, res, n2, true));

    // Verify intermediate widened segment is reported in thin_runs with exact width and blocker.
    bool found_mid = false;
    for (const WidenKeptThinRun& tr : rep.thin_runs) {
        if (tr.net == "VBUS" && tr.start_um.x == Catch::Approx(8000.0) && tr.end_um.x == Catch::Approx(12000.0)) {
            found_mid = true;
            CHECK(tr.actual_width_um == Catch::Approx(380.0));
            CHECK(tr.target_width_um == Catch::Approx(600.0));
            CHECK(tr.shortfall_um == Catch::Approx(220.0));
            CHECK(tr.blocker.find("pad (net BLK)") != std::string::npos);
        }
    }
    CHECK(found_mid);

    const std::string json = format_widen_kept_json(rep);
    CHECK(json.find("\"enabled\": true") != std::string::npos);
    CHECK(json.find("\"gate_accepted\": true") != std::string::npos);
}

TEST_CASE("ImprovementGate rolls back widening cleanly on DRC or connectivity regression", "[widen_kept]") {
    Board b = make_simple_board();
    const int n0 = add_net(b, "PWR", 200.0, 200.0);
    const int n1 = add_net(b, "SIG", 200.0, 200.0);
    add_smd_pad(b, n0, "U1", "1", 0, {4000, 10000}, 300);
    add_smd_pad(b, n0, "U2", "1", 0, {16000, 10000}, 300);
    add_smd_pad(b, n1, "U3", "1", 0, {10000, 11000}, 300);
    add_smd_pad(b, n1, "U4", "1", 0, {14000, 11000}, 300);

    RouteResult base;
    base.nets.resize(b.nets.size());
    base.nets[static_cast<std::size_t>(n0)].connections = 1;
    base.nets[static_cast<std::size_t>(n0)].connections_routed = 1;
    base.nets[static_cast<std::size_t>(n0)].wires.push_back({0, 200.0, {{4000, 10000}, {16000, 10000}}});
    base.nets[static_cast<std::size_t>(n1)].connections = 1;
    base.nets[static_cast<std::size_t>(n1)].connections_routed = 1;
    base.nets[static_cast<std::size_t>(n1)].wires.push_back({0, 200.0, {{10000, 11000}, {14000, 11000}}});

    RouterOptions opt;
    WidenKeptOptions wopt;
    wopt.targets = {{"PWR", 500.0}};

    SECTION("clearance violation triggers rollback") {
        RouteResult res = base;
        const WidenKeptReport rep = widen_kept_copper(b, res, opt, wopt, [&](RouteResult& mutated) {
            // Illegally inflate PWR to 2000 um so it collides with SIG at y = 11000.
            mutated.nets[static_cast<std::size_t>(n0)].wires[0].width = 2000.0;
        });
        CHECK_FALSE(rep.gate_accepted);
        CHECK(rep.gate_rolled_back);
        CHECK(rep.gate_reason.find("rejected") != std::string::npos);
        CHECK(rep.segments_widened == 0);
        REQUIRE(res.nets[static_cast<std::size_t>(n0)].wires.size() == 1);
        CHECK(res.nets[static_cast<std::size_t>(n0)].wires[0].width == Catch::Approx(200.0));
        CHECK(verify_routes(b, res, opt).empty());
        CHECK(krtest::copper_connected(b, res, n0, true));
    }

    SECTION("connectivity break triggers rollback") {
        RouteResult res = base;
        const WidenKeptReport rep = widen_kept_copper(b, res, opt, wopt, [&](RouteResult& mutated) {
            // Break pad-to-pad connectivity on PWR after widening.
            mutated.nets[static_cast<std::size_t>(n0)].wires.clear();
        });
        CHECK_FALSE(rep.gate_accepted);
        CHECK(rep.gate_rolled_back);
        CHECK(rep.gate_reason.find("rejected") != std::string::npos);
        REQUIRE(res.nets[static_cast<std::size_t>(n0)].wires.size() == 1);
        CHECK(res.nets[static_cast<std::size_t>(n0)].wires[0].width == Catch::Approx(200.0));
        CHECK(krtest::copper_connected(b, res, n0, true));
    }
}

TEST_CASE("Edge, cutout, via hole, mask keepout, protected, missing, and already-wide edge cases", "[widen_kept]") {
    Board b = make_simple_board();
    const int n0 = add_net(b, "PWR", 200.0, 200.0);
    const int n1 = add_net(b, "PROT", 200.0, 200.0);
    const int n2 = add_net(b, "OTHER", 200.0, 200.0);
    add_smd_pad(b, n0, "U1", "1", 0, {2000, 610}, 100);
    add_smd_pad(b, n0, "U2", "1", 0, {6000, 610}, 100);
    add_smd_pad(b, n0, "U3", "1", 0, {10000, 10000}, 100);
    add_smd_pad(b, n0, "U4", "1", 0, {14000, 10000}, 100);
    add_smd_pad(b, n0, "U5", "1", 0, {18000, 10000}, 100);
    add_smd_pad(b, n0, "U6", "1", 0, {22000, 10000}, 100);
    add_smd_pad(b, n1, "P1", "1", 0, {4000, 16000}, 200);
    add_smd_pad(b, n1, "P2", "1", 0, {8000, 16000}, 200);

    // 1. Segment near board edge y=0 (edge_clearance 500 + margin 10 = 510; centerline at y=610 -> max hw = 100 -> w=200).
    b.fixed_wires.push_back({n0, 0, 200.0, {{2000, 610}, {6000, 610}}});
    // 2. Segment near a foreign fixed via hole (pos (12000, 10510), drill 300 -> drill/2 + 250 + 10 = 410; dist 510 -> max w = 200).
    b.fixed_wires.push_back({n0, 0, 200.0, {{10000, 10000}, {14000, 10000}}});
    b.fixed_vias.push_back({n2, 0, {12000, 10510}});
    // 3. Segment near a solder-mask opening + board cutout, and already-wide segment.
    b.fixed_wires.push_back({n0, 0, 200.0, {{18000, 10000}, {22000, 10000}}});
    {
        Keepout mko;
        mko.kind = Keepout::Kind::Mask;
        mko.layer = 0;
        mko.shape = Shape::rect(19500, 10200, 20500, 10500);
        mko.clearance = 90.0;
        mko.via_clearance = 90.0;
        mko.name = "M1";
        b.keepouts.push_back(std::move(mko));
    }
    b.cutouts.push_back(Shape::rect(24000, 14000, 26000, 16000));
    b.fixed_wires.push_back({n0, 0, 600.0, {{10000, 4000}, {14000, 4000}}});  // already >= 500
    b.fixed_wires.push_back({n1, 0, 200.0, {{4000, 16000}, {8000, 16000}}});  // protected

    RouteResult res;
    res.nets.resize(b.nets.size());
    RouterOptions opt;
    opt.protected_nets = {"PROT"};
    opt.widen_kept = {{"PWR", 500.0}, {"PROT", 500.0}, {"MISSING_NET", 500.0}};

    const WidenKeptReport rep = widen_kept_copper(b, res, opt);
    REQUIRE(rep.enabled);
    CHECK_FALSE(rep.gate_accepted);
    CHECK_FALSE(rep.gate_rolled_back);  // nothing widened, so not a fault rollback
    REQUIRE(rep.nets.size() == 3);
    CHECK(rep.nets[0].segments_widened == 0);
    CHECK(rep.nets[0].segments_rolled_back == 3);
    CHECK(rep.nets[0].remaining_thin_runs == 3);
    CHECK(rep.nets[1].segments_widened == 0);
    CHECK_FALSE(rep.nets[2].found);
    CHECK(rep.notes.size() >= 2);
    REQUIRE(rep.thin_runs.size() == 3);
    CHECK(rep.thin_runs[0].blocker == "board edge");
    CHECK(rep.thin_runs[1].blocker.find("fixed via") != std::string::npos);
    CHECK(rep.thin_runs[2].blocker.find("solder-mask opening") != std::string::npos);
}

TEST_CASE("Thin runs identify the DRU rule that limits the width", "[widen_kept]") {
    Board b = make_simple_board();
    const int pwr = add_net(b, "PWR");
    add_smd_pad(b, pwr, "U1", "1", 0, {3000, 10000}, 200);
    add_smd_pad(b, pwr, "U2", "1", 0, {15000, 10000}, 200);

    // The keepout is 170 um from the track center. The 10 um margin gives a width limit of 320 um.
    RuleAreaSpec area;
    area.name = "PWR_LIMIT";
    area.is_keepout = true;
    area.keepout.disallow_tracks = true;
    area.outline_um = {{8500, -10450}, {9500, -10450}, {9500, -10170}, {8500, -10170}};
    DruEngineConfig cfg;
    // The first keepout rejects 450 um. Only PWR_LIMIT rejects 321 um.
    RuleAreaSpec outer = area;
    outer.name = "OUTER_LIMIT";
    outer.outline_um = {{8500, -10450}, {9500, -10450}, {9500, -10210}, {8500, -10210}};
    cfg.extra_rule_areas.push_back(outer);
    cfg.extra_rule_areas.push_back(area);
    const DruRuleEngine dru = DruRuleEngine::compile({}, {}, cfg);
    REQUIRE(dru.ok());

    RouterOptions opt;
    opt.widen_kept = {{"PWR", 500.0}};
    opt.dru_engine = &dru;
    RouteResult res;

    SECTION("The DRU limit is below the pad limit") {
        const int blk = add_net(b, "BLK");
        add_smd_pad(b, blk, "U3", "1", 0, {9000, 9365}, 200);
        b.fixed_wires.push_back({pwr, 0, 200.0, {{3000, 10000}, {15000, 10000}}});
        res.nets.resize(b.nets.size());

        RouterOptions pad_only = opt;
        pad_only.dru_engine = nullptr;
        RouteResult control = res;
        const auto pad_report = widen_kept_copper(b, control, pad_only);
        REQUIRE(pad_report.thin_runs.size() == 1);
        CHECK(pad_report.thin_runs[0].actual_width_um == Catch::Approx(450.0));
        CHECK(pad_report.thin_runs[0].blocker == "pad (net BLK)");

        const auto rep = widen_kept_copper(b, res, opt);
        REQUIRE(rep.gate_accepted);
        CHECK(rep.segments_partial_widened == 1);
        REQUIRE(rep.thin_runs.size() == 1);
        CHECK(rep.thin_runs[0].actual_width_um == Catch::Approx(320.0));
        CHECK(rep.thin_runs[0].blocker == "dru rule: DRU keepout/disallow: PWR_LIMIT");
    }

    SECTION("The DRU rule prevents all width increases") {
        b.fixed_wires.push_back({pwr, 0, 320.0, {{3000, 10000}, {15000, 10000}}});
        res.nets.resize(b.nets.size());
        const auto rep = widen_kept_copper(b, res, opt);
        CHECK_FALSE(rep.gate_accepted);
        CHECK_FALSE(rep.gate_rolled_back);
        CHECK(rep.segments_widened == 0);
        REQUIRE(rep.nets.size() == 1);
        CHECK(rep.nets[0].remaining_thin_runs == 1);
        REQUIRE(rep.thin_runs.size() == 1);
        CHECK(rep.thin_runs[0].actual_width_um == Catch::Approx(320.0));
        CHECK(rep.thin_runs[0].blocker == "dru rule: DRU keepout/disallow: PWR_LIMIT");
    }

    SECTION("The gate restores a different segment after a loss of connectivity") {
        res.nets.resize(b.nets.size());
        res.nets[0].wires.push_back({0, 320.0, {{3000, 10000}, {11000, 10000}, {15000, 10000}}});
        const auto rep = widen_kept_copper(b, res, opt, WidenKeptOptions{opt.widen_kept},
                                           [](RouteResult& state) { state.nets[0].wires.clear(); });
        REQUIRE(rep.gate_rolled_back);
        CHECK(rep.segments_widened == 0);
        REQUIRE(rep.thin_runs.size() == 2);
        CHECK(rep.thin_runs[0].blocker == "dru rule: DRU keepout/disallow: PWR_LIMIT");
        CHECK(rep.thin_runs[1].blocker.starts_with("rolled back by ImprovementGate"));
    }

    CHECK(verify_routes(b, res, opt).empty());
    CHECK(krtest::copper_connected(b, res, pwr, true));
}

TEST_CASE("DRU rules, routed via hole, pad clearance override, claimable mask, and partial kept parts",
          "[widen_kept]") {
    Board b = make_simple_board();
    const int n0 = add_net(b, "PWR", 200.0, 200.0);
    const int n1 = add_net(b, "SIG", 200.0, 200.0);
    add_smd_pad(b, n0, "U1", "1", 0, {3000, 10000}, 200);
    add_smd_pad(b, n0, "U2", "1", 0, {15000, 10000}, 200);
    add_smd_pad(b, n0, "U3", "1", 0, {3000, 14000}, 200);
    add_smd_pad(b, n0, "U4", "1", 0, {15000, 14000}, 200);
    add_smd_pad(b, -1, "M1", "1", 0, {9000, 14350}, 100);  // netless pad

    // Pad clearance override with hole.
    PadClearance pc;
    pc.net = n1;
    pc.floor = 250.0;
    pc.copper.push_back({0, Shape::circle({21000, 10000}, 200.0)});
    pc.holes.push_back(Shape::circle({21000, 10000}, 150.0));
    b.pad_clearances.push_back(std::move(pc));

    // Claimable solder-mask opening not touched by PWR (remains closed against widening).
    {
        Keepout cko;
        cko.kind = Keepout::Kind::Mask;
        cko.layer = 0;
        cko.shape = Shape::rect(22500, 10300, 23500, 10600);
        cko.clearance = 100.0;
        cko.via_clearance = 100.0;
        cko.claimable = true;
        cko.name = "CLM";
        b.keepouts.push_back(std::move(cko));
    }
    // Via-only keepout (ignored by tracks).
    {
        Keepout vko;
        vko.kind = Keepout::Kind::Via;
        vko.layer = 0;
        vko.shape = Shape::rect(5500, 9900, 6500, 10100);
        vko.name = "VKO";
        b.keepouts.push_back(std::move(vko));
    }

    // Kept wire that was already partially removed before widen_kept runs.
    b.fixed_wires.push_back({n0, 0, 200.0, {{3000, 14000}, {15000, 14000}}});

    RouteResult res;
    res.nets.resize(b.nets.size());
    res.fixed_wire_removed = {1};
    res.fixed_wire_kept_parts.push_back({0, FixedWire{n0, 0, 200.0, {{3000, 14000}, {15000, 14000}}}});
    // Routed wire on PWR near a routed via of SIG (clear at 200 um; DRU caps PWR width at 320 um).
    res.nets[static_cast<std::size_t>(n0)].wires.push_back({0, 200.0, {{3000, 10000}, {15000, 10000}}});
    res.nets[static_cast<std::size_t>(n1)].vias.push_back({0, {9000, 10800}});

    // Build DRU rule area keepout 170 um away from PWR (y_kicad = -10.0 mm; keepout y = -10.45..-10.17 mm).
    // With clearance margin 10 um, max legal half-width is 160 um (320 um width), triggering binary-search step-down.
    const std::string minimal_pcb_text =
        "(kicad_pcb (version 20241229) (generator \"test\")\n"
        "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "  (net 0 \"\") (net 1 \"PWR\") (net 2 \"SIG\")\n"
        "  (zone (net 0) (net_name \"\") (layer \"F.Cu\") (name \"DRU_KO\")\n"
        "    (keepout (tracks not_allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
        "    (polygon (pts (xy 8.5 -10.45) (xy 9.5 -10.45) (xy 9.5 -10.17) (xy 8.5 -10.17)))\n"
        "  )\n"
        ")\n";
    const KiCadPcb dru_pcb = read_kicad_pcb(minimal_pcb_text);
    KiCadDesignRules dru_rules;
    DruEngineConfig dru_cfg;
    dru_cfg.raw_dru_text =
        "(version 1)\n"
        "(rule \"max_pwr_w\"\n"
        "  (condition \"A.NetName == 'PWR'\")\n"
        "  (constraint track_width (min 0.2mm))\n"
        ")\n";
    const DruRuleEngine dru = DruRuleEngine::compile(dru_pcb, dru_rules, dru_cfg);
    REQUIRE(dru.ok());

    RouterOptions opt;
    opt.dru_engine = &dru;
    opt.widen_kept = {{"PWR", 500.0}};

    const WidenKeptReport rep = widen_kept_copper(b, res, opt);
    REQUIRE(rep.enabled);
    CHECK(rep.gate_accepted);
    CHECK(rep.segments_widened >= 1);
    CHECK(rep.segments_partial_widened >= 1);
    CHECK(verify_routes(b, res, opt).empty());
    bool found_dru_blocker = false;
    for (const WidenKeptThinRun& tr : rep.thin_runs) {
        if (tr.blocker.find("dru rule:") != std::string::npos) {
            found_dru_blocker = true;
            CHECK(tr.actual_width_um <= 320.0 + 1e-6);
            CHECK(tr.actual_width_um > 200.0);
        }
    }
    CHECK(found_dru_blocker);

    // Also route via GridRouter with an unknown --widen-kept net so widen_kept_pass notes forwarding runs.
    {
        RouterOptions miss_opt;
        miss_opt.threads = 1;
        miss_opt.widen_kept = {{"NO_SUCH_NET", 500.0}};
        const RouteResult miss_res = route_board(b, miss_opt);
        CHECK(miss_res.widen_kept.enabled);
        CHECK_FALSE(miss_res.widen_kept.notes.empty());
    }

    // Empty and invalid targets return disabled report cleanly.
    WidenKeptOptions empty_opt;
    CHECK_FALSE(widen_kept_copper(b, res, opt, empty_opt).enabled);
    empty_opt.targets = {{"", 500.0}, {"PWR", -1.0}};
    CHECK_FALSE(widen_kept_copper(b, res, opt, empty_opt).enabled);

    // JSON escaping handles quotes, backslashes, and control chars cleanly.
    WidenKeptReport esc_rep;
    esc_rep.enabled = true;
    esc_rep.gate_reason = "quote\"slash\\tab\tline\nctrl\x01";
    const std::string esc_json = format_widen_kept_json(esc_rep);
    CHECK(esc_json.find("\\\"slash\\\\tab\\tline\\nctrl\\u0001") != std::string::npos);
}
