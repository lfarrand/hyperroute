// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/em3d_volumetric_anim.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <numbers>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace kr {
namespace {
using V = EmVector;
using Axes = std::array<std::vector<double>, 3>;
using Index = std::array<std::size_t, 3>;
constexpr std::array units{"V/m", "A/m", "W/m^2"};
constexpr std::array labels{"E", "H", "S"};
constexpr std::array maps{"Turbo", "Viridis", "Cyan-Amber"};

void check(bool ok, const char *message) {
    if (!ok) throw std::invalid_argument(message);
}
V operator+(V a, V b) {
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
V operator-(V a, V b) {
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
V operator*(V a, double k) {
    return {a[0] * k, a[1] * k, a[2] * k};
}
double dot3(V a, V b) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
V cross3(V a, V b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
double length(V a) {
    return std::hypot(a[0], a[1], a[2]);
}
V unit(V a) {
    double n = length(a);
    check(n > 0 && std::isfinite(n), "Invalid vector");
    return {a[0] / n, a[1] / n, a[2] / n};
}
bool coordinate(double v) {
    return std::abs(v) <= 1e12;
}
std::size_t count(Index n) {
    return n[0] * n[1] * n[2];
}
double db(double magnitude, double ref, const EmVolumeView &v) {
    if (!magnitude) return v.low_db;
    double factor = v.field == EmVolumeField::S ? 10 : 20;
    return std::clamp(factor * (std::log10(magnitude) - std::log10(ref)), v.low_db, v.high_db);
}
} // namespace

EmVector EmVolumeSample::vector(EmVolumeField field) const {
    if (field == EmVolumeField::E) return e;
    if (field == EmVolumeField::H) return h;
    check(field == EmVolumeField::S, "Unknown field");
    return cross3(e, h);
}

Em3dVolumetricAnimator::Em3dVolumetricAnimator(const FieldMesh &mesh, studio::Board board, double hz,
                                               std::string title)
    : axes_{mesh.x, mesh.y, mesh.z}, bodies_(mesh.bodies), board_(std::move(board)), hz_(hz),
      title_(std::move(title)) {
    check(mesh.pass && hz > 0 && std::isfinite(hz), "Supply a checked mesh and the excitation frequency");
    check(!title_.empty() && title_.size() <= 16 &&
              title_.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 .-") ==
                  std::string::npos,
          "Invalid title");
    std::size_t nodes = 1;
    for (unsigned d = 0; d < 3; ++d) {
        auto &axis = axes_[d];
        check(axis.size() >= 2 && nodes <= std::numeric_limits<std::size_t>::max() / axis.size(),
              "Invalid grid dimensions");
        nodes *= axis.size();
        dims_[d] = axis.size() - 1;
        for (std::size_t i = 0; i < axis.size(); ++i)
            check(coordinate(axis[i]) && (!i || axis[i] > axis[i - 1]), "Invalid grid coordinates");
    }
    const auto &b = board_;
    check(b.width && b.height && b.width <= 4096 && b.height <= 4096 &&
              b.texels.size() == 2ull * b.width * b.height && b.pitch_um > 0 && coordinate(b.pitch_um) &&
              b.thickness_um > 0 && coordinate(b.thickness_um) && coordinate(b.bounds.x0) &&
              coordinate(b.bounds.y0) && !b.triangles.empty(),
          "Invalid board texture");
    for (auto &t : b.triangles)
        for (auto p : {t.a, t.b, t.c})
            check(coordinate(p.x) && coordinate(p.y) && coordinate(p.z), "Invalid board vertex");
    for (auto &body : bodies_) {
        auto p = body.bounds;
        for (double x : {p.x0, p.x1, p.y0, p.y1, body.top, body.bottom}) check(coordinate(x), "Invalid body");
        check(!p.empty() && body.top < body.bottom, "Invalid body bounds");
    }
}

void Em3dVolumetricAnimator::capture(const FieldMesh &m, const FdtdResult &a, const FdtdResult &b) {
    check(m.pass && m.x == axes_[0] && m.y == axes_[1] && m.z == axes_[2], "Grid mismatch");
    check(a.dt > 0 && a.dt == b.dt && b.steps > a.steps && b.steps - a.steps == 1, "Use consecutive steps");
    Index stride{1, m.x.size(), m.x.size() * m.y.size()};
    for (const auto *step : {&a, &b}) {
        check(step->fields.size() == stride[2] * m.z.size(), "Wrong node count");
        for (auto &node : step->fields)
            for (double v : node) check(std::isfinite(v), "Non-finite solver field");
    }
    EmVolumeSnapshot frame{a.steps * a.dt * 1e9, dims_, {}};
    frame.samples.reserve(count(dims_));
    for (std::size_t z = 0; z < dims_[2]; ++z)
        for (std::size_t y = 0; y < dims_[1]; ++y)
            for (std::size_t x = 0; x < dims_[0]; ++x) {
                auto n = x + y * stride[1] + z * stride[2];
                EmVolumeSample s{};
                for (unsigned d = 0; d < 3; ++d) {
                    // Average four parallel edges and two opposite faces at two half steps.
                    auto i = stride[(d + 1) % 3], j = stride[(d + 2) % 3], k = stride[d];
                    for (auto q : {n, n + i, n + j, n + i + j}) s.e[d] += 0.25 * a.fields[q][d];
                    for (auto q : {n, n + k}) s.h[d] += 0.25 * a.fields[q][d + 3] + 0.25 * b.fields[q][d + 3];
                }
                frame.samples.push_back(s);
            }
    append(std::move(frame));
}

void Em3dVolumetricAnimator::append(EmVolumeSnapshot s) {
    check(s.cells == dims_ && s.samples.size() == count(dims_), "Wrong cell dimensions");
    check(s.t_ns >= 0 && std::isfinite(s.t_ns) && (frames_.empty() || s.t_ns > frames_.back().t_ns),
          "Times must increase");
    V peaks{};
    for (const auto &sample : s.samples)
        for (unsigned d = 0; d < 3; ++d) {
            double n = length(sample.vector(static_cast<EmVolumeField>(d)));
            check(std::isfinite(n), "Non-finite field magnitude");
            peaks[d] = std::max(peaks[d], n);
        }
    peaks_.push_back(peaks);
    frames_.push_back(std::move(s));
    for (unsigned d = 0; d < 3; ++d) peak_[d] = std::max(peak_[d], peaks[d]);
}

void Em3dVolumetricAnimator::seek(std::size_t index) {
    check(index < size(), "Invalid frame");
    index_ = index;
    phase_ = 0;
}
void Em3dVolumetricAnimator::scrub(double ns) {
    check(size() && std::isfinite(ns), "Invalid time");
    auto it = std::upper_bound(frames_.begin(), frames_.end(), ns,
                               [](double t, const auto &s) { return t < s.t_ns; });
    seek(it == frames_.begin() ? 0 : std::size_t(it - frames_.begin() - 1));
}
void Em3dVolumetricAnimator::set_rate(double rate) {
    check(rate == 0.25 || rate == 0.5 || rate == 1 || rate == 2 || rate == 4, "Invalid rate");
    quarters_ = unsigned(4 * rate);
}
void Em3dVolumetricAnimator::set_reduce_motion(bool enabled) {
    reduced_ = enabled;
    if (enabled) play(false);
}
void Em3dVolumetricAnimator::play(bool enabled) {
    playing_ = enabled && !reduced_ && size() > 1;
}
void Em3dVolumetricAnimator::tick() {
    if (!playing_) return;
    phase_ += quarters_;
    index_ += phase_ / 4;
    phase_ %= 4;
    if (loop_)
        index_ %= size();
    else if (index_ >= size() - 1) {
        seek(size() - 1);
        play(false);
    }
}

double Em3dVolumetricAnimator::reference(const EmVolumeView &v) const {
    check(unsigned(v.field) < 3 && unsigned(v.map) < 3 && v.low_db < v.high_db && v.low_db >= -1000 &&
              v.high_db <= 1000,
          "Invalid field or dB scale");
    double peak = peak_[unsigned(v.field)], ref = v.reference_si.value_or(peak);
    check(peak > 0 && ref > 0 && std::isfinite(ref), "Supply a nonzero field and reference");
    return ref;
}
double Em3dVolumetricAnimator::level_db(double magnitude, const EmVolumeView &v) const {
    check(magnitude >= 0 && std::isfinite(magnitude), "Invalid magnitude");
    return db(magnitude, reference(v), v);
}

namespace {
V colour(EmVolumeMap map, double t) {
    static constexpr V stops[][9] = {{{48, 18, 59},
                                      {70, 107, 227},
                                      {40, 188, 235},
                                      {50, 242, 152},
                                      {164, 252, 60},
                                      {238, 207, 58},
                                      {251, 126, 33},
                                      {209, 48, 5},
                                      {122, 4, 3}},
                                     {{68, 1, 84},
                                      {71, 45, 123},
                                      {59, 82, 139},
                                      {44, 114, 142},
                                      {33, 145, 140},
                                      {40, 174, 128},
                                      {94, 201, 98},
                                      {173, 220, 48},
                                      {253, 231, 37}},
                                     {{8, 23, 60},
                                      {8, 65, 123},
                                      {8, 157, 202},
                                      {37, 219, 242},
                                      {135, 248, 246},
                                      {255, 237, 170},
                                      {255, 195, 77},
                                      {255, 140, 20},
                                      {255, 93, 16}}};
    auto &ramp = stops[unsigned(map)];
    int i = std::min(7, int(8 * t));
    double f = 8 * t - i;
    return ramp[i] * (1 - f) + ramp[i + 1] * f;
}

struct Camera {
    V eye, forward, right, down;
    double focal, centre_y;
    int w, h, scale, top, bottom;

    explicit Camera(const EmVolumeView &v) : eye(v.eye_um), w(int(v.width)), h(int(v.height)) {
        for (auto p : {eye, v.target_um})
            for (double x : p) check(coordinate(x), "Invalid camera");
        forward = unit(v.target_um - eye);
        right = std::abs(forward[2]) == 1 ? V{1, 0, 0} : unit(cross3(forward, {0, 0, -1}));
        down = cross3(forward, right);
        scale = std::min(w / 320, h / 160);
        top = 22 * scale;
        bottom = h - 36 * scale;
        centre_y = (top + bottom) * 0.5;
        focal = 0.5 * (bottom - top) / std::tan(v.fov_y_deg * std::numbers::pi / 360);
    }
    V ray(int x, int y) const {
        return forward + right * ((x + 0.5 - w * 0.5) / focal) + down * ((y + 0.5 - centre_y) / focal);
    }
    V project(V p) const {
        auto q = p - eye;
        double z = dot3(q, forward);
        if (z <= 1e-6) return {};
        return {w * 0.5 + focal * dot3(q, right) / z, centre_y + focal * dot3(q, down) / z, 1 / z};
    }

    // Interpolate reciprocal depth in screen space. All depths use the same ray parameter.
    template <class Paint> void triangle(V a, V b, V c, Paint paint) const {
        auto p = project(a), q = project(b), r = project(c);
        if (!p[2] || !q[2] || !r[2]) return;
        auto u = q - p, v = r - p;
        double det = u[0] * v[1] - u[1] * v[0];
        if (std::abs(det) < 1e-10) return;
        auto limit = [&](int d, int hi, bool end) {
            double bound = end ? std::ceil(std::max({p[d], q[d], r[d]})) : std::min({p[d], q[d], r[d]});
            return int(std::clamp(bound, 0., double(hi)));
        };
        int x0 = limit(0, w, false), x1 = limit(0, w, true), y1 = limit(1, h, true);
        for (int y = limit(1, h, false); y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                double dx = x + 0.5 - p[0], dy = y + 0.5 - p[1];
                double j = (dx * v[1] - dy * v[0]) / det, k = (u[0] * dy - u[1] * dx) / det, i = 1 - j - k;
                if (i >= -1e-10 && j >= -1e-10 && k >= -1e-10)
                    paint(x, y,
                          1 / (std::max(0., i) * p[2] + std::max(0., j) * q[2] + std::max(0., k) * r[2]));
            }
    }
};
struct Pixel {
    double depth = std::numeric_limits<double>::infinity();
    V rgb{};
    double alpha = 1;
};
using Buffer = std::vector<Pixel>;

V texture(const studio::Board &b, studio::Surface surface, V p) {
    if (surface == studio::Surface::Edge) return {164, 136, 77};
    if (surface == studio::Surface::Barrel) return {183, 109, 51};
    auto index = [&](double pos, double start, unsigned size) {
        return unsigned(std::clamp((pos - start) / b.pitch_um, 0., double(size - 1)));
    };
    unsigned x = index(p[0], b.bounds.x0, b.width), y = index(p[1], b.bounds.y0, b.height);
    if (surface == studio::Surface::Back) y += b.height;
    auto t = b.texels[y * b.width + x];
    double nx = (int((t >> 16) & 255) - 128) / 127., ny = (int(t >> 24) - 128) / 127.;
    double light = 1 - 0.38 * nx - 0.42 * ny;
    if (t & studio::Ink) return V{240, 246, 226} * light;
    if ((t & studio::Finished) == studio::Finished) return V{249, 192, 76} * light;
    if (t & studio::Opening) return V{166, 135, 70} * light;
    V mask = t & studio::Copper ? V{31, 142, 92} : V{10, 85, 63};
    return mask * light;
}

void board_pass(const Camera &cam, const studio::Board &b, const std::vector<FieldBody> &bodies,
                Buffer &dst) {
    auto point = [&](studio::Float3 p) -> V { return {p.x, p.y, b.thickness_um * 0.5 - p.z}; };
    for (const auto &t : b.triangles)
        cam.triangle(point(t.a), point(t.b), point(t.c), [&](int x, int y, double z) {
            auto &pixel = dst[y * cam.w + x];
            if (z < pixel.depth) pixel = {z, texture(b, t.surface, cam.eye + cam.ray(x, y) * z)};
        });
    for (const auto &body : bodies) {
        auto box = body.bounds;
        V lo{box.x0, box.y0, body.top}, hi{box.x1, box.y1, body.bottom};
        for (int d = 0; d < 3; ++d)
            for (double side : {lo[d], hi[d]}) {
                V a = lo, u{}, v{};
                a[d] = side;
                int i = (d + 1) % 3, j = (d + 2) % 3;
                u[i] = hi[i] - lo[i];
                v[j] = hi[j] - lo[j];
                auto paint = [&](int x, int y, double z) {
                    auto &p = dst[y * cam.w + x];
                    if (z < p.depth) p = {z, V{33, 37, 47} * (0.65 + 0.36 * d)};
                };
                cam.triangle(a, a + u, a + v, paint);
                cam.triangle(a + u, a + v, a + u + v, paint);
            }
    }
}

void glyph(const Camera &cam, const EmVolumeArrow &arrow, V rgb, Buffer &dst) {
    auto n = arrow.direction;
    V u = unit(cross3(n, std::abs(n[2]) < 0.9 ? V{0, 0, 1} : V{1, 0, 0})), v = cross3(n, u);
    double l = arrow.length_um;
    auto a = arrow.base_um, b = a + n * (0.66 * l), tip = a + n * l;
    auto radial = [&](int i) {
        double angle = i * std::numbers::pi / 4;
        return (u * std::cos(angle) + v * std::sin(angle)) * l;
    };
    for (int i = 0; i < 8; ++i) {
        V r = radial(i), s = radial((i + 1) % 8);
        auto paint = [&](int x, int y, double z) {
            auto &p = dst[y * cam.w + x];
            if (z < p.depth) p = {z, rgb * (0.88 - 0.2 * r[2] / l), arrow.opacity};
        };
        cam.triangle(a + r * .043, a + s * .043, b + r * .043, paint);
        cam.triangle(b + s * .043, a + s * .043, b + r * .043, paint);
        cam.triangle(b + r * .145, b + s * .145, tip, paint);
        cam.triangle(b + r * .145, b + s * .145, b, paint);
    }
}

struct Medium {
    V rgb;
    double absorption;
};
struct RayResult {
    V rgb{};
    double transmission = 1;
    bool volume = false, arrow = false;
    void blend(V colour, double alpha) {
        rgb = rgb + colour * (transmission * alpha);
        transmission *= 1 - alpha;
    }
};

// Integrate each cell over the exact length of the ray in it. A small cell
// on a graded mesh must not disappear between two fixed sample positions.
RayResult march(const Axes &axes, const Index &dims, const std::vector<Medium> &cells, V eye, V ray,
                Pixel board, Pixel arrow) {
    double start = 0, end = board.depth;
    for (int d = 0; d < 3; ++d) {
        auto &axis = axes[d];
        if (ray[d] == 0) {
            if (eye[d] < axis.front() || eye[d] > axis.back()) end = 0;
        } else {
            double a = (axis.front() - eye[d]) / ray[d], b = (axis.back() - eye[d]) / ray[d];
            start = std::max(start, std::min(a, b));
            end = std::min(end, std::max(a, b));
        }
    }
    RayResult out;
    auto insert_arrow = [&] {
        out.arrow = out.transmission > 1e-6;
        out.blend(arrow.rgb, arrow.alpha);
        arrow.depth = std::numeric_limits<double>::infinity();
    };
    if (start < end) {
        Index pos{};
        double scale = length(ray) * 0.001;
        for (int d = 0; d < 3; ++d) {
            const auto &axis = axes[d];
            auto it = std::upper_bound(axis.begin() + 1, axis.end() - 1, eye[d] + start * ray[d]);
            pos[d] = std::size_t(it - axis.begin() - 1);
        }
        while (start < end && out.transmission > 1e-6) {
            double stop = end;
            int axis = -1;
            for (int d = 0; d < 3; ++d)
                if (ray[d] != 0) {
                    auto edge = pos[d] + (ray[d] > 0);
                    double t = (axes[d][edge] - eye[d]) / ray[d];
                    if (t < stop) {
                        stop = t;
                        axis = d;
                    }
                }
            auto &cell = cells[pos[0] + dims[0] * (pos[1] + dims[1] * pos[2])];
            auto integrate = [&](double to) {
                if (to > start && cell.absorption > 0) {
                    out.blend(cell.rgb, -std::expm1(-cell.absorption * scale * (to - start)));
                    out.volume = true;
                }
                start = std::max(start, to);
            };
            if (arrow.depth <= stop) {
                integrate(arrow.depth);
                insert_arrow();
            }
            integrate(stop);
            if (axis < 0) break;
            if (ray[axis] > 0)
                ++pos[axis];
            else
                --pos[axis];
        }
    }
    if (arrow.depth < board.depth) insert_arrow();
    out.blend(board.rgb, 1);
    return out;
}

void put(EmVolumeFrame &image, int w, int x, int y, V rgb) {
    auto off = 4 * (y * w + x);
    for (int i = 0; i < 3; ++i) image.rgba[off + i] = std::uint8_t(std::clamp(rgb[i] + 0.5, 0., 255.));
    image.rgba[off + 3] = 255;
}

// Each byte gives one column. Bit zero is at the top.
void text(EmVolumeFrame &frame, int w, int x, int y, int scale, std::string_view label, V ink) {
    static constexpr std::string_view alphabet =
        "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ.-+=()/^ bdmnszeflativr";
    static constexpr unsigned char glyphs[][5] = {
        {62, 81, 73, 69, 62},  {0, 66, 127, 64, 0},   {98, 81, 73, 73, 70},
        {34, 65, 73, 73, 54},  {24, 20, 18, 127, 16}, {39, 69, 69, 69, 57},
        {62, 73, 73, 73, 50},  {1, 113, 9, 5, 3},     {54, 73, 73, 73, 54},
        {38, 73, 73, 73, 62},  {126, 9, 9, 9, 126},   {127, 73, 73, 73, 54},
        {62, 65, 65, 65, 34},  {127, 65, 65, 34, 28}, {127, 73, 73, 73, 65},
        {127, 9, 9, 9, 1},     {62, 65, 73, 73, 122}, {127, 8, 8, 8, 127},
        {0, 65, 127, 65, 0},   {32, 64, 65, 63, 1},   {127, 8, 20, 34, 65},
        {127, 64, 64, 64, 64}, {127, 2, 12, 2, 127},  {127, 4, 8, 16, 127},
        {62, 65, 65, 65, 62},  {127, 9, 9, 9, 6},     {62, 65, 81, 33, 94},
        {127, 9, 25, 41, 70},  {38, 73, 73, 73, 50},  {1, 1, 127, 1, 1},
        {63, 64, 64, 64, 63},  {31, 32, 64, 32, 31},  {127, 32, 24, 32, 127},
        {99, 20, 8, 20, 99},   {3, 4, 120, 4, 3},     {97, 81, 73, 69, 67},
        {0, 96, 96, 0, 0},     {8, 8, 8, 8, 8},       {8, 8, 62, 8, 8},
        {20, 20, 20, 20, 20},  {0, 28, 34, 65, 0},    {0, 65, 34, 28, 0},
        {64, 32, 28, 2, 1},    {4, 2, 1, 2, 4},       {},
        {127, 72, 68, 68, 56}, {56, 68, 68, 72, 127}, {124, 4, 24, 4, 120},
        {124, 8, 4, 4, 120},   {72, 84, 84, 84, 36},  {68, 100, 84, 76, 68},
        {56, 84, 84, 84, 24},  {8, 126, 9, 1, 2},     {0, 65, 127, 64, 0},
        {32, 84, 84, 84, 120}, {4, 63, 68, 64, 32},   {0, 68, 125, 64, 0},
        {28, 32, 64, 32, 28},  {124, 8, 4, 4, 8}};
    static_assert(std::size(glyphs) == alphabet.size());
    for (char ch : label) {
        auto i = alphabet.find(ch);
        if (i == alphabet.npos) i = alphabet.find(char(ch - 'a' + 'A'));
        if (i != alphabet.npos)
            for (int dx = 0; dx < 5 * scale; ++dx)
                for (int dy = 0; dy < 7 * scale; ++dy)
                    if ((glyphs[i][dx / scale] & (1 << (dy / scale))) && x + dx >= 0 && x + dx < w)
                        put(frame, w, x + dx, y + dy, ink);
        x += scale * 6;
    }
}

std::string number(double x, bool time = false) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    if (time && x < 1e6)
        s << std::fixed << std::setprecision(3);
    else
        s << std::setprecision(5);
    s << x;
    return s.str();
}

void hud(EmVolumeFrame &frame, const Camera &cam, const EmVolumeView &v, const std::string &title,
         double time, double progress) {
    int w = cam.w, h = cam.h, s = cam.scale;
    V white{238, 246, 255}, cyan{103, 231, 255}, panel{9, 19, 35};
    int pad = 8 * s;
    std::string stamp = number(time, true) + " ns";
    std::string lo = number(v.low_db) + " dB", hi = number(v.high_db) + " dB";
    for (int x = 0; x < w; ++x) {
        for (int y = 0; y < cam.top; ++y) put(frame, w, x, y, panel);
        for (int y = cam.bottom; y < h; ++y) put(frame, w, x, y, panel);
        for (int y = 20 * s; y < cam.top; ++y) put(frame, w, x, y, x < w * progress ? cyan : V{38, 61, 81});
    }
    text(frame, w, pad, 6 * s, s, title, white);
    text(frame, w, w - pad - int(stamp.size()) * 6 * s, 6 * s, s, stamp, cyan);
    text(frame, w, pad, h - 30 * s, s, frame.legend, white);
    text(frame, w, pad, h - 15 * s, s, lo, white);
    text(frame, w, w - pad - int(hi.size()) * 6 * s, h - 15 * s, s, hi, white);
    int left = pad + int(lo.size() + 1) * 6 * s, right = w - pad - int(hi.size() + 1) * 6 * s;
    for (int x = left; x < right; ++x)
        for (int y = h - 16 * s; y < h - 7 * s; ++y)
            put(frame, w, x, y, colour(v.map, double(x - left) / (right - left - 1)));
}
} // namespace

EmVolumeFrame Em3dVolumetricAnimator::draw(std::size_t index, const EmVolumeView &v, unsigned workers) const {
    double ref = reference(v);
    check(v.width >= 320 && v.height >= 160 && v.width <= 4096 && v.height <= 2160 && v.fov_y_deg >= 5 &&
              v.fov_y_deg <= 140 && workers && workers <= 64,
          "Invalid camera or worker count");
    check(v.opacity_per_mm >= 0 && std::isfinite(v.opacity_per_mm) && v.arrow_length_um > 0 &&
              coordinate(v.arrow_length_um) && std::isfinite(v.arrow_floor_db) && v.stride[0] &&
              v.stride[1] && v.stride[2],
          "Invalid volume settings");
    const Camera cam(v);
    const auto &s = frames_.at(index);
    EmVolumeFrame frame;
    auto field = unsigned(v.field);
    frame.legend =
        std::string(labels[field]) + " Relative dB (ref = " + number(ref) + " " + units[field] + ")";
    int pixels = cam.w * cam.h;
    frame.rgba.resize(4 * pixels);
    Buffer board(pixels), arrows(pixels);
    board_pass(cam, board_, bodies_, board);
    std::vector<Medium> cells;
    cells.reserve(s.samples.size());
    for (std::size_t i = 0; i < s.samples.size(); ++i) {
        V vector = s.samples[i].vector(v.field);
        double n = length(vector), level = db(n, ref, v), t = (level - v.low_db) / (v.high_db - v.low_db);
        V rgb = colour(v.map, t);
        cells.push_back({rgb, v.opacity_per_mm * t * t});
        if (!v.arrows || !t || level < v.arrow_floor_db) continue;
        Index pos{i % dims_[0], i / dims_[0] % dims_[1], i / dims_[0] / dims_[1]};
        if (pos[0] % v.stride[0] || pos[1] % v.stride[1] || pos[2] % v.stride[2]) continue;
        V centre{};
        for (int d = 0; d < 3; ++d) centre[d] = std::midpoint(axes_[d][pos[d]], axes_[d][pos[d] + 1]);
        EmVolumeArrow arrow{centre, unit(vector), v.arrow_length_um * (0.3 + 0.7 * t), 0.25 + 0.75 * t};
        frame.arrows.push_back(arrow);
        glyph(cam, arrow, rgb * 0.45 + V{148, 148, 148}, arrows);
    }

    // Workers own disjoint rows. Sum their integer counts after the join.
    std::vector<std::size_t> volume(workers), visible(workers);
    auto rows = [&](unsigned worker) {
        for (int y = cam.top + int(worker); y < cam.bottom; y += int(workers))
            for (int x = 0; x < cam.w; ++x) {
                auto i = y * cam.w + x;
                auto base = board[i];
                if (std::isinf(base.depth)) base.rgb = V{7, 13, 27} + V{12, 22, 31} * (double(y) / cam.h);
                auto result = march(axes_, dims_, cells, cam.eye, cam.ray(x, y), base, arrows[i]);
                volume[worker] += result.volume;
                visible[worker] += result.arrow;
                put(frame, cam.w, x, y, result.rgb);
            }
    };
    {
        std::vector<std::jthread> team;
        for (unsigned i = 1; i < workers; ++i) team.emplace_back(rows, i);
        rows(0);
    }
    frame.volume_pixels = std::accumulate(volume.begin(), volume.end(), std::size_t{});
    frame.arrow_pixels = std::accumulate(visible.begin(), visible.end(), std::size_t{});
    double progress =
        size() == 1 ? 1 : (s.t_ns - frames_.front().t_ns) / (frames_.back().t_ns - frames_.front().t_ns);
    hud(frame, cam, v, title_ + "  " + number(hz_ / 1e9) + " GHz", s.t_ns, progress);
    return frame;
}

EmVolumeFrame Em3dVolumetricAnimator::render(const EmVolumeView &v, unsigned workers) const {
    return draw(index_, v, workers);
}

namespace {
std::string be(std::uint32_t value) {
    return {char(value >> 24), char(value >> 16), char(value >> 8), char(value)};
}
std::string chunk(std::string_view type, std::string_view bytes = {}) {
    static constexpr auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (unsigned i = 0; i < t.size(); ++i) {
            auto c = i;
            for (int k = 0; k < 8; ++k) c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0u);
            t[i] = c;
        }
        return t;
    }();
    std::uint32_t crc = 0xffffffff;
    for (auto data : {type, bytes})
        for (unsigned char c : data) crc = table[(crc ^ c) & 255] ^ (crc >> 8);
    std::string result = be(std::uint32_t(bytes.size()));
    result.append(type).append(bytes).append(be(~crc));
    return result;
}

// Use the same zlib stream for PNG and APNG. Stored blocks give identical
// bytes on hosts with different compression libraries.
std::string compress_rows(const EmVolumeFrame &frame, unsigned width) {
    std::string raw;
    auto row = width * 4;
    for (std::size_t i = 0; i < frame.rgba.size(); i += row) {
        raw.push_back(0);
        raw.append(reinterpret_cast<const char *>(frame.rgba.data() + i), row);
    }
    std::string out = "\x78\x01";
    unsigned a = 1, b = 0;
    for (std::size_t i = 0; i < raw.size();) {
        auto n = unsigned(std::min<std::size_t>(65535, raw.size() - i));
        out.append({char(i + n == raw.size()), char(n), char(n >> 8), char(~n), char((~n) >> 8)});
        out.append(raw, i, n);
        for (auto end = i + n; i < end; ++i) {
            a = (a + static_cast<unsigned char>(raw[i])) % 65521;
            b = (a + b) % 65521;
        }
    }
    out += be((b << 16) | a);
    return out;
}

std::ofstream output(const std::filesystem::path &file) {
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(file, std::ios::binary);
    return out;
}
} // namespace

void Em3dVolumetricAnimator::export_animation(const std::filesystem::path &directory, const EmVolumeView &v,
                                              unsigned workers, unsigned fps) const {
    check(fps && fps <= 1000 && size() && size() <= 0x7fffffff, "Invalid frame count or rate");
    auto image = draw(0, v, workers);
    check(std::filesystem::create_directories(directory), "Use a new export directory");
    auto movie = output(directory / "animation.png");
    auto wh = be(v.width) + be(v.height);
    auto header = "\x89PNG\r\n\x1a\n" + chunk("IHDR", wh + std::string{8, 6, 0, 0, 0});
    movie << header << chunk("acTL", be(unsigned(size())) + be(0));
    std::ostringstream json;
    json.imbue(std::locale::classic());
    auto xyz = [&](auto p) { json << '[' << p[0] << ',' << p[1] << ',' << p[2] << ']'; };
    json << std::setprecision(17) << "{\"schema\":\"kr.em3d.animation.v1\",\"title\":\"" << title_
         << "\",\"excitation_hz\":" << hz_ << ",\"fps\":" << fps << ",\"field\":\""
         << labels[unsigned(v.field)] << "\",\"unit\":\"" << units[unsigned(v.field)]
         << "\",\"reference_si\":" << reference(v) << ",\"reference_source\":\""
         << (v.reference_si ? "declared" : "series peak") << "\",\"low_db\":" << v.low_db
         << ",\"high_db\":" << v.high_db << ",\"map\":\"" << maps[unsigned(v.map)]
         << "\",\"opacity_per_mm\":" << v.opacity_per_mm << ",\"arrows\":" << (v.arrows ? "true" : "false")
         << ",\"arrow_floor_db\":" << v.arrow_floor_db << ",\"arrow_length_um\":" << v.arrow_length_um
         << ",\"stride\":";
    xyz(v.stride);
    json << ",\"cells\":";
    xyz(dims_);
    json << ",\"camera\":{\"width\":" << v.width << ",\"height\":" << v.height
         << ",\"fov_y_deg\":" << v.fov_y_deg << ",\"eye_um\":";
    xyz(v.eye_um);
    json << ",\"target_um\":";
    xyz(v.target_um);
    json << "},\"frames\":[";
    unsigned sequence = 0;
    for (std::size_t i = 0; i < size(); ++i) {
        if (i) image = draw(i, v, workers);
        auto data = compress_rows(image, v.width);
        auto idat = chunk("IDAT", data);
        auto png = header + idat + chunk("IEND");
        std::ostringstream name_stream;
        name_stream.imbue(std::locale::classic());
        name_stream << "frame-" << std::setfill('0') << std::setw(6) << i << ".png";
        auto name = name_stream.str();
        auto still = output(directory / name);
        still << png;
        still.close();
        movie << chunk("fcTL", be(sequence++) + wh + be(0) + be(0) +
                                   std::string{0, 1, char(fps >> 8), char(fps), 0, 0});
        if (i)
            movie << chunk("fdAT", be(sequence++) + data);
        else
            movie << idat;
        const auto &p = peaks_[i];
        json << (i ? "," : "") << "{\"file\":\"" << name << "\",\"t_ns\":" << frames_[i].t_ns
             << ",\"peak_e_v_m\":" << p[0] << ",\"peak_h_a_m\":" << p[1] << ",\"peak_s_w_m2\":" << p[2]
             << ",\"sha256\":\"" << input_sha256(png) << "\"}";
    }
    movie << chunk("IEND");
    movie.close();
    auto manifest = output(directory / "manifest.json");
    manifest << json.str() << "]}\n";
    manifest.close();
}
} // namespace kr
