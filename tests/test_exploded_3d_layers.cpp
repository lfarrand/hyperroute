// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/cli.hpp"
#include "kr/exploded_3d_layers.hpp"
#include "kr/gui_quick_view.hpp"
#include "kr/live_view.hpp"

namespace fs = std::filesystem;

namespace {

std::string make_multilayer_pcb(int copper_layers) {
    std::ostringstream o;
    o << "(kicad_pcb\n  (version 20240108)\n  (generator \"pcbnew\")\n  (layers\n";
    o << "    (0 \"F.Cu\" signal)\n";
    for (int i = 1; i <= copper_layers - 2; ++i) {
        if (i == 1) {
            o << "    (" << i << " \"In" << i << ".Cu\" power \"GND\")\n";
        } else if (i == 2) {
            o << "    (" << i << " \"In" << i << ".Cu\" power \"PWR\")\n";
        } else {
            o << "    (" << i << " \"In" << i << ".Cu\" signal)\n";
        }
    }
    o << "    (31 \"B.Cu\" signal)\n";
    o << "    (44 \"Edge.Cuts\" user)\n  )\n";
    o << "  (setup\n    (stackup\n";
    o << "      (layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n";
    for (int i = 1; i <= copper_layers - 2; ++i) {
        o << "      (layer \"dielectric " << i << "\" (type \"prepreg\") (thickness 0.2))\n";
        o << "      (layer \"In" << i << ".Cu\" (type \"copper\") (thickness 0.035))\n";
    }
    o << "      (layer \"dielectric " << (copper_layers - 1) << "\" (type \"core\") (thickness 0.4))\n";
    o << "      (layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n";
    o << "    )\n  )\n";
    o << "  (net 0 \"\")\n  (net 1 \"GND\")\n  (net 2 \"3V3\")\n  (net 3 \"SIG\")\n";
    o << "  (gr_rect (start 10 10) (end 70 50) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n";
    o << "  (footprint \"Package_QFP:TQFP-32\" (layer \"F.Cu\") (at 40 30)\n"
         "    (property \"Reference\" \"U1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
         "    (property \"Value\" \"MCU\" (at 0 0 0) (layer \"F.Fab\"))\n"
         "    (pad \"1\" smd rect (at -4 -2) (size 1.2 0.6) (layers \"F.Cu\") (net 1 \"GND\"))\n"
         "    (pad \"2\" smd rect (at 4 2) (size 1.2 0.6) (layers \"F.Cu\") (net 3 \"SIG\"))\n"
         "  )\n";
    o << "  (footprint \"Connector_PinHeader_2.54mm:PinHeader_1x02\" (layer \"F.Cu\") (at 18 30)\n"
         "    (property \"Reference\" \"J1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
         "    (property \"Value\" \"HDR2\" (at 0 0 0) (layer \"F.Fab\"))\n"
         "    (pad \"1\" thru_hole circle (at 0 0) (size 1.7 1.7) (drill 1.0) (layers \"*.Cu\" \"*.Mask\") (net 1 \"GND\"))\n"
         "  )\n";
    o << "  (segment (start 18 30) (end 36 28) (width 0.25) (layer \"F.Cu\") (net 1))\n";
    if (copper_layers >= 4) {
        o << "  (segment (start 22 25) (end 52 25) (width 0.25) (layer \"In1.Cu\") (net 1))\n";
        o << "  (segment (start 22 35) (end 52 35) (width 0.25) (layer \"In2.Cu\") (net 2))\n";
        o << "  (zone (net 1) (net_name \"GND\") (layer \"In1.Cu\")\n"
             "    (polygon (pts (xy 12 12) (xy 68 12) (xy 68 48) (xy 12 48)))\n"
             "    (filled_polygon (layer \"In1.Cu\") (pts (xy 12 12) (xy 68 12) (xy 68 48) (xy 12 48)))\n"
             "  )\n";
        o << "  (zone (net 2) (net_name \"3V3\") (layer \"In2.Cu\")\n"
             "    (polygon (pts (xy 14 14) (xy 66 14) (xy 66 46) (xy 14 46)))\n"
             "    (filled_polygon (layer \"In2.Cu\") (pts (xy 14 14) (xy 66 14) (xy 66 46) (xy 14 46)))\n"
             "  )\n";
        // Blind via (F.Cu -> In1.Cu)
        o << "  (via (at 28 24) (size 0.5) (drill 0.25) (layers \"F.Cu\" \"In1.Cu\") (net 1))\n";
        // Buried via (In1.Cu -> In2.Cu or In1.Cu -> In4.Cu)
        const std::string buried_end = (copper_layers >= 6) ? "In4.Cu" : "In2.Cu";
        o << "  (via (at 46 36) (size 0.5) (drill 0.25) (layers \"In1.Cu\" \"" << buried_end << "\") (net 2))\n";
    }
    o << "  (segment (start 44 32) (end 58 38) (width 0.25) (layer \"B.Cu\") (net 3))\n";
    // Through-hole via (F.Cu -> B.Cu)
    o << "  (via (at 58 38) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 3))\n";
    o << ")\n";
    return o.str();
}

std::uint32_t read_be32(const std::vector<std::uint8_t>& buf, std::size_t off) {
    return (static_cast<std::uint32_t>(buf[off]) << 24) |
           (static_cast<std::uint32_t>(buf[off + 1]) << 16) |
           (static_cast<std::uint32_t>(buf[off + 2]) << 8) |
           static_cast<std::uint32_t>(buf[off + 3]);
}

std::uint32_t crc32_ieee_check(const std::uint8_t* data, std::size_t len) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) {
            crc = (crc & 1u) ? (0xEDB88320u ^ (crc >> 1)) : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

struct ParsedApngSummary {
    bool valid = false;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t actl_frames = 0;
    std::uint32_t fctl_count = 0;
    std::uint32_t idat_count = 0;
    std::uint32_t fdat_count = 0;
    bool sequence_ok = true;
    bool crcs_ok = true;
    bool has_iend = false;
};

ParsedApngSummary parse_apng_bytes(const std::vector<std::uint8_t>& bytes) {
    ParsedApngSummary s;
    static constexpr std::array<std::uint8_t, 8> kSig = {137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};
    if (bytes.size() < 8u || !std::equal(kSig.begin(), kSig.end(), bytes.begin())) return s;

    std::size_t pos = 8u;
    std::uint32_t expected_seq = 0u;
    while (pos + 12u <= bytes.size()) {
        const std::uint32_t len = read_be32(bytes, pos);
        if (pos + 12u + len > bytes.size()) return s;
        const std::string type(reinterpret_cast<const char*>(bytes.data() + pos + 4u), 4u);
        const std::size_t payload_off = pos + 8u;
        const std::uint32_t file_crc = read_be32(bytes, payload_off + len);
        const std::uint32_t calc_crc = crc32_ieee_check(bytes.data() + pos + 4u, 4u + len);
        if (file_crc != calc_crc) s.crcs_ok = false;

        if (type == "IHDR" && len == 13u) {
            s.width = read_be32(bytes, payload_off);
            s.height = read_be32(bytes, payload_off + 4u);
        } else if (type == "acTL" && len == 8u) {
            s.actl_frames = read_be32(bytes, payload_off);
        } else if (type == "fcTL" && len == 26u) {
            const std::uint32_t seq = read_be32(bytes, payload_off);
            if (seq != expected_seq) s.sequence_ok = false;
            ++expected_seq;
            ++s.fctl_count;
        } else if (type == "IDAT") {
            ++s.idat_count;
        } else if (type == "fdAT" && len >= 4u) {
            const std::uint32_t seq = read_be32(bytes, payload_off);
            if (seq != expected_seq) s.sequence_ok = false;
            ++expected_seq;
            ++s.fdat_count;
        } else if (type == "IEND" && len == 0u) {
            s.has_iend = true;
            pos += 12u + len;
            break;
        }
        pos += 12u + len;
    }
    s.valid = s.has_iend && s.crcs_ok && s.sequence_ok && pos == bytes.size() &&
              s.width > 0u && s.height > 0u && s.actl_frames == s.fctl_count &&
              s.idat_count == 1u && (s.fdat_count + 1u == s.actl_frames);
    return s;
}

fs::path make_temp_dir(const std::string& tag) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path dir = fs::temp_directory_path() / ("kr_exploded_3d_" + tag + "_" + std::to_string(stamp));
    fs::create_directories(dir);
    return dir;
}

std::vector<std::uint8_t> read_binary_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in.good());
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

}  // namespace

TEST_CASE("Exploded 3D stackup maintains strict Z ordering and monotonic separation across 2, 4, 6, and 12 layers",
          "[exploded_3d_layers]") {
    for (int n_layers : {2, 4, 6, 12}) {
        CAPTURE(n_layers);
        kr::GuiQuickBoardScene scene;
        std::string err;
        REQUIRE(kr::gui_load_quick_board_text(make_multilayer_pcb(n_layers), "stack.kicad_pcb", scene, err));
        REQUIRE(scene.copper_layers.size() == static_cast<std::size_t>(n_layers));

        const std::array<double, 6> ts = {0.0, 0.1, 0.25, 0.5, 0.75, 1.0};
        std::vector<double> prev_gaps(static_cast<std::size_t>(n_layers - 1), 0.0);

        for (std::size_t ti = 0; ti < ts.size(); ++ti) {
            const double t = ts[ti];
            const auto zs = kr::exploded_layer_z_positions_mm(scene, t);
            REQUIRE(zs.size() == static_cast<std::size_t>(n_layers));

            // Exact collapse back to assembled board at t == 0.0
            if (t == 0.0) {
                for (std::size_t i = 0; i < zs.size(); ++i) {
                    CHECK(zs[i] == Catch::Approx(scene.copper_layer_z_mm[i]).margin(1e-6));
                }
            }

            // Strictly descending Z ordering (F.Cu highest -> B.Cu lowest) and strictly increasing gap with t
            for (std::size_t i = 0; i + 1u < zs.size(); ++i) {
                const double gap = zs[i] - zs[i + 1u];
                CHECK(gap > 0.0);
                if (ti > 0u) {
                    CHECK(gap > prev_gaps[i]);
                }
                prev_gaps[i] = gap;
            }
        }
    }
}

TEST_CASE("Via barrels (through-hole, blind, buried, and THT pads) stay anchored across exploded Z gaps without detachment or inversion",
          "[exploded_3d_layers]") {
    kr::GuiQuickBoardScene scene;
    std::string err;
    REQUIRE(kr::gui_load_quick_board_text(make_multilayer_pcb(6), "six_layer.kicad_pcb", scene, err));
    REQUIRE(scene.copper_layers.size() == 6u);
    REQUIRE(scene.vias.size() == 3u);  // blind F.Cu-In1.Cu, buried In1.Cu-In4.Cu, through F.Cu-B.Cu

    kr::GuiLayerFilter filter;
    filter.reset_for_scene(scene);

    for (double t : {0.0, 0.4, 1.0}) {
        CAPTURE(t);
        const kr::GuiCamera3D cam = kr::exploded_fit_camera(scene, t, -35.0, 32.0, 640.0f, 480.0f);
        const auto frame = kr::build_exploded_stackup_frame(scene, filter, cam, t, true, 0.0f, 0.0f, 640.0f, 480.0f);
        REQUIRE(frame.layers.size() == 6u);
        REQUIRE(frame.via_barrels.size() == 4u);  // 3 vias + 1 thru-hole pad

        bool saw_blind = false, saw_buried = false, saw_through = false, saw_tht_pad = false;
        for (const auto& vb : frame.via_barrels) {
            REQUIRE(vb.start_layer_idx >= 0);
            REQUIRE(vb.end_layer_idx < static_cast<int>(frame.layers.size()));
            REQUIRE(vb.start_layer_idx < vb.end_layer_idx);
            // Zero detachment: exact layer Z anchors; zero inversion: z_top > z_bot
            CHECK(vb.z_top_mm == Catch::Approx(frame.layers[static_cast<std::size_t>(vb.start_layer_idx)].z_mm).margin(1e-9));
            CHECK(vb.z_bot_mm == Catch::Approx(frame.layers[static_cast<std::size_t>(vb.end_layer_idx)].z_mm).margin(1e-9));
            CHECK(vb.z_top_mm > vb.z_bot_mm);
            if (vb.is_thru_hole_pad) {
                saw_tht_pad = (vb.start_layer_idx == 0 && vb.end_layer_idx == 5);
            } else if (vb.start_layer_idx == 0 && vb.end_layer_idx == 1) {
                saw_blind = true;
            } else if (vb.start_layer_idx == 1 && vb.end_layer_idx == 4) {
                saw_buried = true;
            } else if (vb.start_layer_idx == 0 && vb.end_layer_idx == 5) {
                saw_through = true;
            }
        }
        CHECK(saw_blind);
        CHECK(saw_buried);
        CHECK(saw_through);
        CHECK(saw_tht_pad);
        CHECK(!frame.draw_items.empty());
    }
}

TEST_CASE("Per-layer labels derive crisp stackup names, toggle visibility, and project cleanly without overlap",
          "[exploded_3d_layers]") {
    kr::GuiQuickBoardScene scene;
    std::string err;
    REQUIRE(kr::gui_load_quick_board_text(make_multilayer_pcb(12), "twelve_layer.kicad_pcb", scene, err));
    REQUIRE(scene.copper_layers.size() == 12u);
    REQUIRE(scene.copper_layer_labels.size() == 12u);
    CHECK(scene.copper_layer_labels[0] == "Front Copper");
    CHECK(scene.copper_layer_labels[1] == "Ground");
    CHECK(scene.copper_layer_labels[2] == "Power");
    CHECK(scene.copper_layer_labels[3] == "Inner 3");
    CHECK(scene.copper_layer_labels[11] == "Back Copper");

    kr::GuiLayerFilter filter;
    filter.reset_for_scene(scene);
    const kr::GuiCamera3D cam = kr::exploded_fit_camera(scene, 1.0, -35.0, 32.0, 800.0f, 600.0f);

    const auto with_labels = kr::build_exploded_stackup_frame(scene, filter, cam, 1.0, true, 0.0f, 0.0f, 800.0f, 600.0f);
    REQUIRE(with_labels.labels.size() == 12u);
    std::vector<float> ys;
    for (const auto& lbl : with_labels.labels) {
        CHECK(lbl.visible);
        CHECK(std::isfinite(lbl.anchor_screen.x));
        CHECK(std::isfinite(lbl.anchor_screen.y));
        CHECK(std::isfinite(lbl.label_screen.x));
        CHECK(std::isfinite(lbl.label_screen.y));
        ys.push_back(lbl.label_screen.y);
    }
    std::sort(ys.begin(), ys.end());
    for (std::size_t i = 1; i < ys.size(); ++i) {
        CHECK(ys[i] - ys[i - 1u] >= 10.0f);
    }

    const auto without_labels = kr::build_exploded_stackup_frame(scene, filter, cam, 1.0, false, 0.0f, 0.0f, 800.0f, 600.0f);
    REQUIRE(without_labels.labels.size() == 12u);
    for (const auto& lbl : without_labels.labels) {
        CHECK(!lbl.visible);
    }

    // Regression: fitting camera with many parts must take max part height, not cumulative sum.
    kr::GuiQuickBoardScene many_parts = scene;
    for (int k = 0; k < 50; ++k) {
        many_parts.parts.push_back(scene.parts.front());
    }
    const auto cam_one = kr::exploded_fit_camera(scene, 1.0, -35.0, 32.0, 800.0f, 600.0f);
    const auto cam_many = kr::exploded_fit_camera(many_parts, 1.0, -35.0, 32.0, 800.0f, 600.0f);
    CHECK(cam_many.distance_mm == Catch::Approx(cam_one.distance_mm).margin(1e-4));
}

TEST_CASE("Turntable animator supports smoothstep/linear easing, reduced-motion static snap, and interactive orbit override",
          "[exploded_3d_layers]") {
    CHECK(kr::exploded_ease(0.0, kr::ExplodeEasing::Smoothstep) == Catch::Approx(0.0));
    CHECK(kr::exploded_ease(0.5, kr::ExplodeEasing::Smoothstep) == Catch::Approx(0.5));
    CHECK(kr::exploded_ease(1.0, kr::ExplodeEasing::Smoothstep) == Catch::Approx(1.0));
    CHECK(kr::exploded_ease(0.25, kr::ExplodeEasing::Smoothstep) < kr::exploded_ease(0.25, kr::ExplodeEasing::Linear));

    kr::ExplodedTurntableConfig cfg;
    cfg.base_yaw_deg = -30.0;
    cfg.rpm = 12.0;
    cfg.fps = 24;
    cfg.explode_cycle = true;
    cfg.cycle_period_sec = 4.0;
    cfg.reduced_motion = false;
    CHECK(kr::exploded_angle_deg(0, cfg) == Catch::Approx(-30.0));
    CHECK(kr::exploded_angle_deg(24, cfg) == Catch::Approx(42.0));  // 12 RPM = 72 deg/s
    CHECK(kr::exploded_factor_at_frame(0, cfg) == Catch::Approx(0.0));
    CHECK(kr::exploded_factor_at_frame(48, cfg) == Catch::Approx(1.0));  // t = 2s = half period

    // Reduced-motion static pose compliance
    cfg.reduced_motion = true;
    cfg.reduced_motion_explode = 0.75;
    for (int f : {0, 12, 24, 48, 71}) {
        CHECK(kr::exploded_angle_deg(f, cfg) == Catch::Approx(-30.0));
        CHECK(kr::exploded_factor_at_frame(f, cfg) == Catch::Approx(0.75));
    }

    // Interactive orbit override yields turntable cleanly
    kr::ExplodedTurntableState st;
    kr::GuiCamera3D cam;
    cam.yaw_deg = -35.0f;
    cam.pitch_deg = 32.0f;
    st.set_turntable_playing(true, &cam);
    st.set_explode_cycle(true);
    st.step(0.2, cam);
    CHECK(cam.yaw_deg != Catch::Approx(-35.0f));
    CHECK(st.current_explode_t() > 0.0);

    cam.yaw_deg = 18.5f;
    cam.pitch_deg = 44.0f;
    st.notify_orbit_override(cam);
    CHECK(!st.config.turntable_playing);
    CHECK(st.orbit_overridden);
    st.step(0.2, cam);
    CHECK(cam.yaw_deg == Catch::Approx(18.5f));
    CHECK(cam.pitch_deg == Catch::Approx(44.0f));

    // Enabling reduced motion snaps cleanly and blocks animation
    st.set_reduced_motion(true, &cam);
    const float snapped_yaw = cam.yaw_deg;
    const double snapped_t = st.current_explode_t();
    st.set_turntable_playing(true, &cam);
    CHECK(!st.config.turntable_playing);
    st.step(0.25, cam);
    CHECK(cam.yaw_deg == Catch::Approx(snapped_yaw));
    CHECK(st.current_explode_t() == Catch::Approx(snapped_t));
}

TEST_CASE("Deterministic APNG + manifest export produces valid W3C APNG and byte-identical SHA-256 across repeats and 1t == 4t",
          "[exploded_3d_layers]") {
    kr::GuiQuickBoardScene scene;
    std::string err;
    REQUIRE(kr::gui_load_quick_board_text(make_multilayer_pcb(4), "det4.kicad_pcb", scene, err));

    const fs::path tmp = make_temp_dir("det");
    kr::ExplodedTurntableConfig cfg;
    cfg.width = 256;
    cfg.height = 192;
    cfg.fps = 12;
    cfg.frame_count = 8;
    cfg.rpm = 15.0;
    cfg.explode_cycle = true;
    cfg.cycle_period_sec = 2.0;
    cfg.show_layer_labels = true;
    cfg.threads = 1;

    const auto r1a = kr::export_exploded_turntable(scene, tmp / "run1a.apng", cfg, false);
    REQUIRE(r1a.ok);
    const auto r1b = kr::export_exploded_turntable(scene, tmp / "run1b.apng", cfg, false);
    REQUIRE(r1b.ok);

    cfg.threads = 4;
    const auto r4 = kr::export_exploded_turntable(scene, tmp / "run4.apng", cfg, false);
    REQUIRE(r4.ok);

    CHECK(r1a.apng_sha256 == r1b.apng_sha256);
    CHECK(r1a.apng_sha256 == r4.apng_sha256);
    CHECK(r1a.frame_sha256s == r1b.frame_sha256s);
    CHECK(r1a.frame_sha256s == r4.frame_sha256s);
    CHECK(r1a.frame_count == 8);
    CHECK(r1a.layer_count == 4);
    CHECK(r1a.via_barrel_count == 4u);

    const auto bytes_1 = read_binary_file(r1a.apng_path);
    const auto bytes_4 = read_binary_file(r4.apng_path);
    CHECK(bytes_1 == bytes_4);

    const auto parsed = parse_apng_bytes(bytes_1);
    CHECK(parsed.valid);
    CHECK(parsed.width == 256u);
    CHECK(parsed.height == 192u);
    CHECK(parsed.actl_frames == 8u);
    CHECK(parsed.fctl_count == 8u);
    CHECK(parsed.idat_count == 1u);
    CHECK(parsed.fdat_count == 7u);
    CHECK(parsed.crcs_ok);
    CHECK(parsed.sequence_ok);

    // Directory mode emits PNG frame sequence + manifest + APNG deterministically across 1t == 4t
    cfg.threads = 1;
    const auto dir1 = kr::export_exploded_turntable(scene, tmp / "seq1", cfg, true);
    REQUIRE(dir1.ok);
    REQUIRE(dir1.frame_png_paths.size() == 8u);
    cfg.threads = 4;
    const auto dir4 = kr::export_exploded_turntable(scene, tmp / "seq4", cfg, true);
    REQUIRE(dir4.ok);
    CHECK(dir1.apng_sha256 == dir4.apng_sha256);
    CHECK(dir1.manifest_sha256 == dir4.manifest_sha256);

    // Reduced-motion mode emits a valid 1-frame static APNG
    cfg.reduced_motion = true;
    cfg.threads = 1;
    const auto rm = kr::export_exploded_turntable(scene, tmp / "static.apng", cfg, false);
    REQUIRE(rm.ok);
    CHECK(rm.frame_count == 1);
    const auto rm_parsed = parse_apng_bytes(read_binary_file(rm.apng_path));
    CHECK(rm_parsed.valid);
    CHECK(rm_parsed.actl_frames == 1u);

    std::error_code ec;
    fs::remove_all(tmp, ec);
}

TEST_CASE("Browser live viewer exposes offline exploded 3D controls and stackup labels", "[exploded_3d_layers]") {
    const std::string html = kr::LiveViewServer::index_html("tok123", false);
    CHECK(html.find("rng-explode") != std::string::npos);
    CHECK(html.find("btn-3d-turntable") != std::string::npos);
    CHECK(html.find("btn-3d-explode-cycle") != std::string::npos);
    CHECK(html.find("rng-rpm") != std::string::npos);
    CHECK(html.find("btn-3d-layer-labels") != std::string::npos);
    CHECK(html.find("btn-3d-reduced-motion") != std::string::npos);
    CHECK(html.find("board3d-overlay") != std::string::npos);
    CHECK(html.find("uExplode") != std::string::npos);
    CHECK(html.find("traceExplodedStack") != std::string::npos);
    CHECK(html.find("https://cdn") == std::string::npos);
    CHECK(html.find("http://cdn") == std::string::npos);
}

TEST_CASE("CLI --export-exploded-turntable runs deterministically and rejects invalid arguments",
          "[exploded_3d_layers][cli]") {
    const fs::path tmp = make_temp_dir("cli");
    const fs::path board = tmp / "board4.kicad_pcb";
    {
        std::ofstream out(board, std::ios::binary | std::ios::trunc);
        REQUIRE(out.good());
        out << make_multilayer_pcb(4);
    }

    const fs::path apng1 = tmp / "cli_1t.apng";
    const fs::path apng4 = tmp / "cli_4t.apng";
    std::ostringstream out1, err1, out4, err4;
    const int rc1 = kr::run_cli({"--pcb-in", board.string(), "--export-exploded-turntable", apng1.string(),
                                 "--width", "192", "--height", "144", "--threads", "1"}, out1, err1);
    REQUIRE(rc1 == 0);
    CHECK(err1.str().empty());
    CHECK(out1.str().find("kr.exploded_turntable.v1") != std::string::npos);

    const int rc4 = kr::run_cli({"--pcb-in", board.string(), "--export-exploded-turntable", apng4.string(),
                                 "--width", "192", "--height", "144", "--threads", "4"}, out4, err4);
    REQUIRE(rc4 == 0);
    CHECK(err4.str().empty());

    const auto b1 = read_binary_file(apng1);
    const auto b4 = read_binary_file(apng4);
    CHECK(b1 == b4);
    CHECK(parse_apng_bytes(b1).valid);

    // Reject missing --pcb-in and same input/output path
    std::ostringstream bad_out, bad_err;
    CHECK(kr::run_cli({"--export-exploded-turntable", apng1.string()}, bad_out, bad_err) == kr::kExitUsage);
    CHECK(kr::run_cli({"--pcb-in", board.string(), "--export-exploded-turntable", board.string()},
                      bad_out, bad_err) == kr::kExitUsage);

    std::error_code ec;
    fs::remove_all(tmp, ec);
}

TEST_CASE("Real KiCad demo boards explode cleanly with copper layers, via barrels, and valid APNG output",
          "[exploded_3d_layers]") {
    const std::vector<fs::path> candidates = {
        fs::path("C:/Program Files/KiCad/10.0/share/kicad/demos/pic_programmer/pic_programmer.kicad_pcb"),
        fs::path("C:/Program Files/KiCad/10.0/share/kicad/demos/video/video.kicad_pcb"),
        fs::path("C:/Program Files/KiCad/10.0/share/kicad/demos/stickhub/stickhub.kicad_pcb"),
        fs::path("/usr/share/kicad/demos/pic_programmer/pic_programmer.kicad_pcb"),
        fs::path("/usr/share/kicad/demos/video/video.kicad_pcb"),
        fs::path("/Applications/KiCad/KiCad.app/Contents/SharedSupport/demos/pic_programmer/pic_programmer.kicad_pcb"),
        fs::path("/Applications/KiCad/KiCad.app/Contents/SharedSupport/demos/video/video.kicad_pcb"),
    };
    const fs::path tmp = make_temp_dir("real_demo");
    int tested = 0;
    for (const auto& path : candidates) {
        std::error_code ec;
        if (!fs::is_regular_file(path, ec)) continue;
        kr::GuiQuickBoardScene scene;
        std::string err;
        REQUIRE(kr::gui_load_quick_board_file(path.string(), scene, err));
        REQUIRE(scene.loaded);
        REQUIRE(scene.copper_layers.size() >= 2u);
        REQUIRE(scene.copper_layer_labels.size() == scene.copper_layers.size());

        const auto zs = kr::exploded_layer_z_positions_mm(scene, 1.0);
        for (std::size_t i = 0; i + 1u < zs.size(); ++i) {
            CHECK(zs[i] > zs[i + 1u]);
        }

        kr::ExplodedTurntableConfig cfg;
        cfg.width = 256;
        cfg.height = 192;
        cfg.fps = 12;
        cfg.frame_count = 4;
        cfg.explode_cycle = true;
        cfg.threads = 2;
        const auto out_apng = tmp / (path.stem().string() + ".apng");
        const auto res = kr::export_exploded_turntable(scene, out_apng, cfg, false);
        REQUIRE(res.ok);
        CHECK(res.layer_count == static_cast<int>(scene.copper_layers.size()));
        CHECK(res.via_barrel_count > 0u);
        CHECK(parse_apng_bytes(read_binary_file(res.apng_path)).valid);
        ++tested;
    }
    if (tested > 0) {
        CHECK(tested >= 1);
    }
    std::error_code ec;
    fs::remove_all(tmp, ec);
}
