// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/studio_rt_pathtracer.hpp"
#include <catch2/catch_test_macros.hpp>
#include <cstdlib>
#include <fstream>
#include <set>

namespace {
using namespace kr::studio;

kr::KiCadPcb coupon() {
    return kr::read_kicad_pcb(R"pcb((kicad_pcb
      (general (thickness 1.2))
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
      (setup (pad_to_mask_clearance 0.05))
      (gr_rect (start 0 0) (end 10 8) (layer "Edge.Cuts"))
      (gr_circle (center 8 6) (end 8.6 6) (layer "Edge.Cuts"))
      (gr_line (start 0 2) (end 10 2) (width 0.4) (layer "F.SilkS"))
      (gr_line (start 0 2) (end 10 2) (width 0.4) (layer "B.SilkS"))
      (gr_curve (pts (xy 1 1) (xy 2 1) (xy 3 1) (xy 4 1)) (width 0.12) (layer "B.SilkS"))
      (gr_text "A9" (at 2 6 15) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.13))))
      (gr_text "Ω" (at 5 7) (layer "B.SilkS") (effects (font (face "Book") (size 0.8 0.8))))
      (gr_text "M" (at 4 6) (layer "F.SilkS") (hide yes) (effects (font (size 1 1))))
      (gr_rect (start 4 4) (end 5 5) (fill yes) (layer "F.Mask"))
      (footprint "Coupon" (layer "F.Cu") (at 2 2)
        (fp_text reference "R1" (at 0 4 30) (layer "B.SilkS")
          (effects (font (size 1 1) (thickness 0.13)) (justify mirror)))
        (fp_line (start 0 1) (end 2 1) (width 0.12) (layer "B.SilkS"))
        (pad "1" smd roundrect (at 0 0) (size 1 1) (roundrect_rratio 0.2) (layers "F.Cu" "F.Mask"))
        (pad "2" thru_hole circle (at 2 0) (size 1.5 1.5) (drill 0.75) (layers "*.Cu" "*.Mask"))
        (pad "" np_thru_hole oval (at 4 0) (size 1.6 1) (drill oval 1.6 1) (layers "*.Cu" "*.Mask"))
        (pad "3" smd rect (at 6 0) (size 1 1) (layers "F.Cu"))
        (pad "4" smd roundrect (at 4 4) (size 1 1) (roundrect_rratio 0.2) (layers "F.Cu" "F.Mask") (solder_mask_margin -0.1)))
      (via (at 9 4) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu"))
      (segment (start 1 4) (end 8 4) (width 0.3) (layer "F.Cu"))
      (arc (start 2 3) (mid 3 4) (end 4 3) (width 0.2) (layer "B.Cu"))
      (zone (layer "B.Cu") (polygon (pts (xy 4 4) (xy 5 4) (xy 5 5) (xy 4 5)))
        (filled_polygon (layer "B.Cu") (pts (xy 4 4) (xy 5 4) (xy 5 5) (xy 4 5))))
    ))pcb");
}
unsigned at(const Board& b, double x, double y, unsigned face = 0) {
    return b.texels.at((face * b.height + unsigned(y * 1000 / b.pitch_um)) * b.width +
                       unsigned(x * 1000 / b.pitch_um));
}
template <typename T> std::vector<T> read(const char* name) {
    std::ifstream file(name, std::ios::binary | std::ios::ate);
    REQUIRE(file.good());
    std::vector<T> v(size_t(file.tellg()) / sizeof(T));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(v.data()), v.size() * sizeof(T));
    REQUIRE(file.good());
    return v;
}
std::array<double, 3> mean(const Frame& f) {
    REQUIRE(f.error.empty());
    REQUIRE_FALSE(f.rgb.empty());
    for (auto* buf : {&f.rgb, &f.normal, &f.albedo}) {
        REQUIRE(buf->size() == f.rgb.size());
        REQUIRE(std::all_of(buf->begin(), buf->end(), [](auto c) { return std::isfinite(c.x + c.y + c.z); }));
    }
    std::array<double, 3> v{};
    for (auto c : f.rgb) {
        v[0] += c.x;
        v[1] += c.y;
        v[2] += c.z;
    }
    for (auto& x : v)
        x /= f.rgb.size();
    return v;
}
void no_bleed(const Board& b) {
    REQUIRE(std::none_of(b.texels.begin(), b.texels.end(),
                         [](auto t) { return (t & Ink) && (t & (Opening | Void | Pad)); }));
}
TEST_CASE("Studio stackup, relief, mask apertures and silk clipping", "[studio][bake]") {
    auto pcb = coupon();
    auto b = bake(pcb);
    REQUIRE(b.pitch_um == 20);
    REQUIRE(b.thickness_um == 1200);
    REQUIRE(b.texels == bake(pcb).texels);
    REQUIRE((at(b, 2, 2) & Finished) == Finished);
    REQUIRE((at(b, 2.53, 2) & Finished) == Opening);
    REQUIRE((at(b, 6.45, 6) & Finished) == Copper);
    REQUIRE((at(b, 8, 2) & Finished) == Copper);
    REQUIRE((at(b, 4, 2) & Void) != 0);
    REQUIRE((at(b, 6.6, 2) & Void) != 0);
    REQUIRE((at(b, 8, 6) & Void) != 0);
    REQUIRE((at(b, 9, 4) & Void) != 0);
    REQUIRE((at(b, 9.3, 4) & Finished) == Copper);
    REQUIRE((at(b, 4.5, 4) & Finished) == Finished);
    REQUIRE((at(b, 4.5, 4.5) & Finished) == Opening);
    REQUIRE((at(b, 4.5, 4.5, 1) & Copper) != 0);
    REQUIRE((at(b, 3, 4, 1) & Copper) != 0);
    REQUIRE((at(b, 3, 4) >> 8 & 255) == 50);
    REQUIRE((at(b, 3, 4.14) >> 24) != 128);
    REQUIRE((at(b, 1, 2) >> 8 & 255) > 15);
    REQUIRE((at(b, 3, 3, 1) & Ink) != 0);
    REQUIRE((at(b, 3, 1, 1) & Ink) != 0);
    REQUIRE((at(b, 6.29, 6.29) & Finished) == Finished);
    no_bleed(b);
    for (unsigned side : {0u, 1u}) {
        size_t ink = 0;
        for (unsigned y = 250; y < 350; ++y)
            for (unsigned x = 25; x < 170; ++x)
                ink += (b.texels[(side * b.height + y) * b.width + x] & Ink) != 0;
        REQUIRE(ink > 100);
    }
    pcb.vias.front().protection.tent_front = kr::ViaFeature::No;
    kr::KiCadZone zone;
    zone.layers = {"B.Mask"};
    zone.outline_um = {{100, 100}, {900, 100}, {900, 900}, {100, 900}};
    pcb.zones.push_back(zone);
    auto& fill = pcb.zones.front().filled_polygons.front().pts_um;
    for (int i = 0; i < 20; ++i)
        fill.push_back({4000., 4990. - 45 * i});
    b = bake(pcb);
    REQUIRE((at(b, 9.3, 4) & Finished) == Finished);
    REQUIRE((at(b, .5, .5, 1) & Opening) != 0);
    auto limited = bake(pcb, {.max_dimension = 100, .texture_budget = 8192, .font = {}});
    REQUIRE(limited.texels.size() * 4 <= 8192);
    REQUIRE(limited.width <= 100);
    REQUIRE_THROWS(bake({}));
    REQUIRE_THROWS(bake(pcb, {.pitch_um = 0, .font = {}}));
}
TEST_CASE("Studio pigments and metallic finishes remain distinct", "[studio][bake]") {
    auto pcb = coupon();
    std::set<std::array<float, 3>> masks, finishes;
    for (auto mask : {Mask::Green, Mask::MatteBlack, Mask::White, Mask::Blue, Mask::Red, Mask::Purple}) {
        auto b = bake(pcb, {.mask = mask, .font = {}});
        auto m = b.mask_rgb[0];
        masks.insert({m.x, m.y, m.z});
        REQUIRE(b.mask_rgb[0] != b.masked_copper_rgb[0]);
    }
    for (auto finish : {Finish::ENIG, Finish::HASL, Finish::ImmersionSilver, Finish::OSP}) {
        auto b = bake(pcb, {.finish = finish, .font = {}});
        auto f = b.metal_rgb;
        finishes.insert({f.x, f.y, f.z});
        REQUIRE((at(b, 2, 2) & Finished) == Finished);
        REQUIRE((at(b, 8, 2) & Finished) == Copper);
    }
    REQUIRE(masks.size() == 6);
    REQUIRE(finishes.size() == 4);
}
#ifdef KR_STUDIO_FREETYPE
TEST_CASE("Offline font rasterization respects pad stencil", "[studio][bake]") {
    auto path = std::getenv("KR_STUDIO_TEST_FONT");
    if (!path) SKIP("Supply an offline TrueType font in KR_STUDIO_TEST_FONT");
    auto bytes = read<unsigned char>(path);
    auto pcb = coupon();
    auto b = bake(pcb, {.font = bytes});
    REQUIRE(b.texels != bake(pcb).texels);
    no_bleed(b);
    bytes.resize(4);
    REQUIRE_THROWS(bake(pcb, {.font = bytes}));
}
#endif
TEST_CASE("Perspective, polygonal aperture and physical focus plane", "[studio][rt]") {
    Settings s;
    auto& c = s.camera;
    auto a = camera_ray(s, 0, 3);
    auto x = [](Ray r, float z) { return r.origin.x + (z - r.origin.z) * r.direction.x / r.direction.z; };
    REQUIRE(std::abs(x(a, 0) - 2 * x(a, 50000)) < .1);
    REQUIRE(std::abs(x(a, 0) + 36000) < 130);
    c.f_stop = 2;
    c.focus_point_um = Float3{0, 0, 30000};
    for (auto blades : {0u, 6u}) {
        c.blades = blades;
        auto r = camera_ray(s, 0, 3);
        REQUIRE(std::hypot(r.origin.x, r.origin.y) <= 12500.01);
        REQUIRE(std::abs(x(r, 30000) - x(a, 30000)) < .1);
        REQUIRE(std::abs(x(r, 0) - x(a, 0)) > 5);
    }
    c.fov_deg = 60;
    c.focus_distance_um = 70000;
    REQUIRE(std::abs(x(camera_ray(s, 0, 3), 30000) + 40415) < 160);
    c.ortho_width_um = 50000;
    REQUIRE(camera_ray(s, 0, 1).direction == camera_ray(s, 500, 2).direction);
    c.eye_um = c.target_um;
    REQUIRE_THROWS(camera_ray(s, 0, 1));
    s.spp = 0;
    REQUIRE_THROWS(camera_ray(s, 0, 1));
}
Settings probe(float x, float y) {
    Settings s;
    s.width = s.height = 1;
    s.spp = 64;
    s.camera.eye_um = {x, y, 10000};
    s.camera.target_um = {x, y, 0};
    s.camera.ortho_width_um = 5;
    return s;
}
TEST_CASE("Rays cross drilled and milled voids and see plated walls", "[studio][rt]") {
    auto b = bake(coupon());
    for (auto xy : {kr::Vec2{4000, 2000}, {6000, 2000}, {8000, 6000}, {9000, 4000}}) {
        auto f = render(b, probe(static_cast<float>(xy.x), static_cast<float>(xy.y)));
        REQUIRE(f.albedo[0] == Float3{});
        REQUIRE(f.rgb[0].y > 0);
    }
    auto back = probe(4500, 4500);
    back.camera.eye_um.z = -10000;
    REQUIRE(render(b, back).normal[0].z < -.99f);
    auto s = probe(4000, 2000);
    s.camera.eye_um.z = 0;
    s.camera.target_um = {5000, 2000, 0};
    auto f = render(b, s);
    REQUIRE(f.albedo[0].x > .9f);
    REQUIRE(f.normal[0].x < -.9f);
    s = probe(8000, 6000);
    s.camera.eye_um.z = 0;
    s.camera.target_um = {9000, 6000, 0};
    REQUIRE(render(b, s).albedo[0].x < .5f);
    s = probe(2000, 2000);
    REQUIRE(render(b, s).albedo[0].x > .95f);
    REQUIRE(render(b, probe(8000, 2000)).albedo[0].x < .5f);
    s.gpu = true;
    auto bad = render(b, s);
    REQUIRE_FALSE(bad.used_gpu);
    REQUIRE_FALSE(bad.error.empty());
    REQUIRE(bad.rgb.empty());
    REQUIRE_THROWS(render({}, s));
}
void furnace(std::span<const unsigned> code) {
    auto b = bake(coupon());
    auto s = probe(1000, 1000);
    s.white_furnace = true;
    s.gpu = !code.empty();
    s.spirv = code;
    s.width = s.height = 8;
    s.spp = 1024;
    b.mask_rgb[0] = {1, 1, 1};
    for (float coat : {0.f, 1.f}) {
        s.clearcoat = coat;
        auto f = render(b, s);
        REQUIRE(f.used_gpu == s.gpu);
        for (double v : mean(f)) {
            CAPTURE(v, coat);
            REQUIRE(std::abs(v - 1) < .01);
        }
    }
}
TEST_CASE("CPU white furnace and seeded studio AOVs", "[studio][rt]") {
    furnace({});
    auto b = bake(coupon());
    auto s = studio_setup(b, 63, 43);
    s.clearcoat_roughness = .4f;
    auto a = render(b, s);
    REQUIRE(mean(a)[0] > 0);
    REQUIRE(a.rgb == render(b, s).rgb);
    ++s.seed;
    REQUIRE(a.rgb != render(b, s).rgb);
    s.lights[0].half_u_um = {};
    REQUIRE_THROWS(render(b, s));
}
#ifdef KR_STUDIO_VULKAN
TEST_CASE("Ray queries agree with reference and repeat on device", "[studio][rt][vulkan]") {
    auto shader = std::getenv("KR_STUDIO_TEST_SPV");
    if (!shader) SKIP("Supply compiled shader in KR_STUDIO_TEST_SPV");
    auto code = read<unsigned>(shader);
    furnace(code);
    auto holes = bake(coupon());
    auto ray = probe(4000, 2000);
    ray.gpu = true;
    ray.spirv = code;
    auto pass = render(holes, ray);
    REQUIRE(pass.used_gpu);
    REQUIRE(pass.albedo.at(0) == Float3{});
    auto board = std::getenv("KR_STUDIO_TEST_BOARD");
    auto b = bake(board ? kr::read_kicad_pcb_file(board) : coupon());
    auto s = studio_setup(b, 101, 69);
    s.spp = 64;
    s.spirv = code;
    s.camera.f_stop = 32;
    s.camera.blades = 7;
    auto cpu = mean(render(b, s));
    s.gpu = true;
    if (auto device = std::getenv("KR_STUDIO_TEST_DEVICE")) s.device = device;
    auto first = render(b, s);
    INFO(first.error);
    REQUIRE(first.used_gpu);
    auto gpu = mean(first);
    for (int i = 0; i < 3; ++i)
        REQUIRE(std::abs(cpu[i] - gpu[i]) < .001);
    for (int i = 0; i < 4; ++i) {
        auto again = render(b, s);
        REQUIRE(again.rgb == first.rgb);
        REQUIRE(again.albedo == first.albedo);
        REQUIRE(again.normal == first.normal);
    }
    s.device = "absent device";
    auto bad = render(b, s);
    REQUIRE_FALSE(bad.used_gpu);
    REQUIRE_FALSE(bad.error.empty());
}
#endif
} // namespace
