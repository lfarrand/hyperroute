// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/studio_post_stage.hpp"
#include "kr/checkpoint.hpp"
#include <algorithm>
#include <bit>
#include <numbers>

namespace kr {
using namespace studio_math;
namespace {
using Bytes = std::vector<std::uint8_t>;
void require(bool valid) {
    if (!valid) throw std::invalid_argument("invalid studio frame or shot");
}
bool finite_rgb(Vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
double sat(double x) { return std::clamp(x, 0., 1.); }
Vec3 map_rgb(Vec3 a, auto f) { return {f(a.x), f(a.y), f(a.z)}; }
double square(Vec3 v) { return dot(v, v); }
void put(Bytes& v, uint64_t w, int bytes = 4, bool big = false) {
    for (int i = 0; i < bytes; ++i)
        v.push_back(uint8_t(w >> (8 * (big ? bytes - 1 - i : i))));
}
void string0(Bytes& v, std::string_view s) {
    v.insert(v.end(), s.begin(), s.end());
    v.push_back(0);
}
void real(Bytes& v, float x) {
    require(std::isfinite(x));
    put(v, std::bit_cast<uint32_t>(x));
}
void write(const std::filesystem::path& path, const Bytes& v, const StudioCancel& cancel) {
    if (cancel && cancel()) return;
    std::string error;
    if (!write_file_atomic(path, {reinterpret_cast<const char*>(v.data()), v.size()}, &error))
        throw std::runtime_error(error);
}
void chunk(Bytes& out, std::string_view name, const Bytes& data) {
    put(out, data.size(), 4, true);
    auto start = out.size();
    out.insert(out.end(), name.begin(), name.end());
    out.insert(out.end(), data.begin(), data.end());
    uint32_t crc = ~0u;
    for (size_t i = start; i < out.size(); ++i) {
        crc ^= out[i];
        for (int j = 0; j < 8; ++j)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
    }
    const uint32_t final_crc = ~crc;
    put(out, final_crc, 4, true);
}
// EXR scanlines shuffle even bytes before odd bytes, then difference
// neighbouring bytes with a bias of 128 before signed run coding.
Bytes pack(const Bytes& raw) {
    Bytes v, out;
    for (size_t parity : {0, 1})
        for (size_t i = parity; i < raw.size(); i += 2)
            v.push_back(raw[i]);
    for (size_t i = v.size() - 1; i > 0; --i)
        v[i] = uint8_t(v[i] - v[i - 1] + 128);
    auto repeat = [&](size_t i) {
        size_t n = 1;
        while (i + n < v.size() && v[i + n] == v[i] && n < 128)
            ++n;
        return n;
    };
    for (size_t i = 0; i < v.size();) {
        size_t n = repeat(i);
        if (n >= 3) {
            out.push_back(uint8_t(n - 1));
            out.push_back(v[i]);
            i += n;
        } else {
            auto start = i++;
            while (i < v.size() && i - start < 127 && repeat(i) < 3)
                ++i;
            out.push_back(uint8_t(start - i));
            out.insert(out.end(), v.begin() + start, v.begin() + i);
        }
    }
    return out;
}
} // namespace
bool StudioAov::valid() const {
    size_t n = size_t(width) * height;
    auto plane = [&](const auto& x) {
        return x.size() == n && std::all_of(x.begin(), x.end(), finite_rgb);
    };
    return n > 0 && n <= 100000000 && plane(radiance) && plane(albedo) && plane(normal);
}
Vec3 studio_tone(Vec3 rgb, StudioTone tone, double stops) {
    if (!std::isfinite(stops)) stops = 0;
    auto v = map_rgb(rgb, [&](double x) {
        return x > 0 ? std::min(x * exp2(std::clamp(stops, -24., 24.)), 1.e20) : 0.;
    });
    auto srgb = [](double x) {
        x = sat(x);
        return x <= .0031308 ? 12.92 * x : 1.055 * pow(x, 1 / 2.4) - .055;
    };
    if (tone == StudioTone::ACES)
        return map_rgb(v, [&](double x) {
            x = std::clamp(x, 0., 1e6);
            // Scale the ACES fit by its asymptote. Keep detail above white.
            return srgb((2.43 / 2.51) * x * (2.51 * x + .03) / (x * (2.43 * x + .59) + .14));
        });
    // AgX in linear Rec.709. Fit the contrast response in normalized log exposure.
    Vec3 inset{dot(v, {.84247906, .0784336, .07922375}), dot(v, {.04232824, .87846864, .07916613}),
               dot(v, {.04237565, .0784336, .87914297})};
    auto c = map_rgb(inset, [](double a) {
        double x = std::max(0., (log2(std::max(a, 1e-12)) + 12.47393) / 16.5);
        if (x > .9) x = 1 - .1 / (1 + 10 * (x - .9));
        return (((((15.5 * x - 40.14) * x + 31.96) * x - 6.868) * x + .4298) * x + .1191) * x - .00232;
    });
    Vec3 outset{dot(c, {1.196879, -.09802, -.09903}), dot(c, {-.0528969, 1.151903, -.098961}),
                dot(c, {-.0529716, -.0980435, 1.151074})};
    return map_rgb(outset, [&](double x) { return srgb(pow(sat(x), 2.2)); });
}
std::vector<Vec3> studio_denoise(const StudioAov& a, unsigned levels, const StudioOidn& plugin,
                                 const StudioCancel& cancel) {
    require(a.valid() && levels <= 8);
    auto src = a.radiance;
    std::vector<Vec3> dst(src.size());
    if (plugin && plugin(a.width, a.height, src, dst, cancel) &&
        std::all_of(dst.begin(), dst.end(), finite_rgb))
        return dst;
    constexpr int kernel[] = {1, 4, 6, 4, 1};
    for (unsigned l = 0; l < levels; ++l) {
        int step = 1 << l;
        for (int y = 0; y < int(a.height); ++y) {
            if (cancel && cancel()) return {};
            for (int x = 0; x < int(a.width); ++x) {
                auto i = size_t(y) * a.width + x;
                Vec3 sum{};
                double norm = 0;
                // Use a wider range for the first pass. The guides still isolate printed edges.
                double sigma = (.026 + .28 * std::min(1., sqrt(square(src[i])))) / (1 + .35 * l);
                for (int dy = -2; dy <= 2; ++dy)
                    for (int dx = -2; dx <= 2; ++dx) {
                        int xx = x + step * dx, yy = y + step * dy;
                        if (xx < 0 || yy < 0 || xx >= int(a.width) || yy >= int(a.height)) continue;
                        auto j = size_t(yy) * a.width + xx;
                        double edge = 240 * square(sub(a.albedo[i], a.albedo[j])) +
                                      50 * square(sub(a.normal[i], a.normal[j]));
                        if (edge > 16) continue;
                        double delta = square(sub(src[i], src[j])) / (sigma * sigma);
                        double weight = kernel[dx + 2] * kernel[dy + 2] * exp(-edge - .5 * delta);
                        sum = add(sum, mul(src[j], weight));
                        norm += weight;
                    }
                dst[i] = mul(sum, 1 / norm);
            }
        }
        src.swap(dst);
    }
    return src;
}
void studio_png(const StudioAov& a, const std::filesystem::path& path, unsigned bits, StudioTone tone,
                double stops, const StudioCancel& cancel) {
    require(a.valid() && (bits == 8 || bits == 16) && std::isfinite(stops));
    Bytes out{137, 80, 78, 71, 13, 10, 26, 10}, hdr, raw;
    put(hdr, a.width, 4, true);
    put(hdr, a.height, 4, true);
    hdr.insert(hdr.end(), {uint8_t(bits), 2, 0, 0, 0});
    chunk(out, "IHDR", hdr);
    chunk(out, "sRGB", {0});
    for (size_t i = 0; i < a.radiance.size(); ++i) {
        if (i % a.width == 0) {
            if (cancel && cancel()) return;
            raw.push_back(0);
        }
        auto c = studio_tone(a.radiance[i], tone, stops);
        for (double x : {c.x, c.y, c.z})
            put(raw, std::lround(x * ((1u << bits) - 1)), bits / 8, true);
    }
    Bytes z{0x78, 1};
    unsigned x = 1, y = 0;
    for (size_t i = 0; i < raw.size();) {
        auto n = std::min<size_t>(65535, raw.size() - i);
        z.push_back(i + n == raw.size());
        put(z, n, 2);
        put(z, 65535 - n, 2);
        for (size_t j = 0; j < n; ++j) {
            auto byte = raw[i++];
            z.push_back(byte);
            x = (x + byte) % 65521;
            y = (y + x) % 65521;
        }
    }
    put(z, (y << 16) | x, 4, true);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    write(path, out, cancel);
}
void studio_exr(const StudioAov& a, const std::filesystem::path& path, bool rle, const StudioCancel& cancel) {
    require(a.valid());
    Bytes out, channels, box, one;
    put(out, 20000630);
    put(out, 2);
    auto attr = [&](auto name, auto type, const Bytes& v) {
        string0(out, name);
        string0(out, type);
        put(out, v.size());
        out.insert(out.end(), v.begin(), v.end());
    };
    for (auto ch : {"B", "G", "R"}) {
        string0(channels, ch);
        put(channels, 2);
        put(channels, 0);
        put(channels, 1);
        put(channels, 1);
    }
    channels.push_back(0);
    attr("channels", "chlist", channels);
    attr("compression", "compression", {uint8_t(rle)});
    put(box, 0, 8);
    put(box, a.width - 1);
    put(box, a.height - 1);
    attr("dataWindow", "box2i", box);
    attr("displayWindow", "box2i", box);
    attr("lineOrder", "lineOrder", {0});
    real(one, 1);
    attr("pixelAspectRatio", "float", one);
    attr("screenWindowCenter", "v2f", Bytes(8));
    attr("screenWindowWidth", "float", one);
    out.push_back(0);
    auto table = out.size();
    out.resize(table + 8 * a.height);
    for (size_t y = 0; y < a.height; ++y) {
        if (cancel && cancel()) return;
        Bytes raw;
        for (auto ch : {&Vec3::z, &Vec3::y, &Vec3::x})
            for (unsigned x = 0; x < a.width; ++x)
                real(raw, float(a.radiance[y * a.width + x].*ch));
        if (rle) {
            auto packed = pack(raw);
            if (packed.size() < raw.size()) raw.swap(packed);
        }
        for (unsigned i = 0; i < 8; ++i)
            out[table + 8 * y + i] = uint8_t(uint64_t(out.size()) >> (i * 8));
        put(out, y);
        put(out, raw.size());
        out.insert(out.end(), raw.begin(), raw.end());
    }
    write(path, out, cancel);
}
StudioLens studio_lens(const Box3& box, const StudioShot& s) {
    require(!box.empty() && s.width && s.height && s.focal_mm >= 35 && s.focal_mm <= 105 &&
            s.f_stop >= 1.8 && s.f_stop <= 16);
    Vec3 dir;
    switch (s.preset) {
    case StudioPreset::HeroMacro:
        dir = {-.55, .85, .67};
        break;
    case StudioPreset::Studio:
        dir = {.35, .85, 1.3};
        break;
    case StudioPreset::Iso:
        dir = {1, 1, 1};
        break;
    case StudioPreset::Top:
        dir = {0, 0, 1};
        break;
    case StudioPreset::Bottom:
        dir = {0, 0, -1};
        break;
    }
    auto axis = unit(dir), target = mul(add(box.min, box.max), .5);
    auto right = unit(cross({0, 1, 0}, axis)), down = cross(axis, right);
    // Tilt about the camera right axis. Turn the full frame about board Z.
    if (s.pitch_deg || s.yaw_deg) {
        const double pitch = s.pitch_deg * std::numbers::pi / 180;
        const double yaw = s.yaw_deg * std::numbers::pi / 180;
        auto turn = [yaw](Vec3 v) {
            return Vec3{v.x * std::cos(yaw) - v.y * std::sin(yaw),
                        v.x * std::sin(yaw) + v.y * std::cos(yaw), v.z};
        };
        axis = turn(add(mul(axis, std::cos(pitch)), mul(down, std::sin(pitch))));
        right = turn(right);
        down = cross(axis, right);
    }
    double slope = 36. / s.focal_mm / s.width, distance = 0;
    for (double x : {box.min.x, box.max.x})
        for (double y : {box.min.y, box.max.y})
            for (double z : {box.min.z, box.max.z}) {
                auto d = sub({x, y, z}, target);
                distance = std::max(distance, dot(d, axis) + 2.2 / slope *
                                                                 std::max(abs(dot(d, right)) / s.width,
                                                                          abs(dot(d, down)) / s.height));
            }
    require(distance > 0);
    if (s.preset == StudioPreset::HeroMacro) distance *= .7;
    // Set the crop after the fit. Keep the eye and target parallel during a pan.
    require(s.zoom >= .25 && s.zoom <= 12 && abs(s.pan_x) <= 2 && abs(s.pan_y) <= 2);
    slope /= s.zoom;
    target = sub(target, mul(add(mul(right, s.pan_x * s.width), mul(down, s.pan_y * s.height)),
                             distance * slope));
    return {add(target, mul(axis, distance)),
            mul(axis, -1),
            right,
            down,
            target,
            s.focus_um > 0 ? s.focus_um : distance,
            slope,
            500 * s.focal_mm * s.zoom / s.f_stop};
}
void StudioDock::cancel() {
    ++*epoch_;
    count_ = 0;
    frame_ = {};
}
void StudioDock::configure(StudioShot shot) {
    require(shot.width && shot.height && shot.spp && std::isfinite(shot.focal_mm) &&
            std::isfinite(shot.f_stop) && std::isfinite(shot.focus_um));
    shot.focal_mm = std::clamp(shot.focal_mm, 35., 105.);
    shot.f_stop = std::clamp(shot.f_stop, 1.8, 16.);
    cancel();
    shot_ = shot;
}
StudioBatch StudioDock::request() const {
    auto rev = epoch_->load();
    auto batch = shot_;
    batch.spp = count_ < shot_.spp ? 1 : 0;
    return {batch, count_, rev, [epoch = epoch_, rev] { return *epoch != rev; }};
}
bool StudioDock::present(const StudioBatch& job, StudioAov batch) {
    if (job.revision != *epoch_ || job.first_sample != count_ || count_ >= shot_.spp ||
        batch.width != shot_.width || batch.height != shot_.height || !batch.valid())
        return false;
    if (!count_)
        frame_ = std::move(batch);
    else
        for (size_t i = 0; i < batch.radiance.size(); ++i) {
            auto blend = [&](auto plane) {
                auto& v = (frame_.*plane)[i];
                v = add(v, mul(sub((batch.*plane)[i], v), 1. / (count_ + 1)));
            };
            blend(&StudioAov::radiance);
            blend(&StudioAov::albedo);
            blend(&StudioAov::normal);
        }
    ++count_;
    return true;
}
bool StudioDock::focus(const Box3& box, const StudioParts& parts, Vec2 pixel,
                       std::span<const studio::Triangle> board) {
    if (!(pixel.x >= 0 && pixel.y >= 0 && pixel.x < shot_.width && pixel.y < shot_.height)) return false;
    auto l = studio_lens(box, shot_);
    auto d = add(l.forward, add(mul(l.right, (pixel.x + .5 - .5 * shot_.width) * l.pixel_slope),
                                mul(l.down, (pixel.y + .5 - .5 * shot_.height) * l.pixel_slope)));
    double near = INFINITY;
    auto intersect = [&](Vec3 a, Vec3 b, Vec3 c) {
        auto u = sub(b, a), w = sub(c, a), p = cross(d, w);
        double det = dot(u, p);
        if (abs(det) < 1e-12) return;
        auto r = sub(l.eye, a), q = cross(r, u);
        double x = dot(r, p) / det, y = dot(d, q) / det, z = dot(w, q) / det;
        if (x >= 0 && y >= 0 && x + y <= 1 && z > 0) near = std::min(near, z);
    };
    auto position = [&](studio::Float3 v) {
        return Vec3{v.x, v.y, v.z + (parts.assembly.instances.empty() ? 0. : std::copysign(20., v.z))};
    };
    for (auto& t : board) intersect(position(t.a), position(t.b), position(t.c));
    for (auto& inst : parts.assembly.instances) {
        auto& m = parts.assembly.prototypes.at(inst.prototype);
        for (auto& t : m.triangles) {
            auto v = [&](int k) { return point(inst.transform, m.vertices.at(t[k]).position_um); };
            intersect(v(0), v(1), v(2));
        }
    }
    if (!std::isfinite(near)) return false;
    cancel();
    shot_.focus_um = near;
    return true;
}
StudioExport StudioDock::still(bool four_k) const {
    auto s = shot_;
    s.width = four_k ? 3840 : 2048;
    s.height = std::max(1u, unsigned(std::lround(double(s.width) * shot_.height / shot_.width)));
    return {s, epoch_->load(), s.tone, s.bits};
}
} // namespace kr
