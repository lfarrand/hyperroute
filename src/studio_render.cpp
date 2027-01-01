// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/studio_render.hpp"

#include "gui_png.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <locale>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

constexpr std::array cameras{"Fit", "Iso", "Top", "Bottom", "Front", "Right", "Back", "Studio"};
constexpr std::array filters{"none", "local", "oidn"};
constexpr double epsilon = 0.001;  // Micrometres.

Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 operator*(Vec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
Vec3 product(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
double dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 unit(Vec3 a) { return a * (1 / std::sqrt(dot(a, a))); }
Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

std::size_t pixels(const StudioSettings& s) {
    // The PNG writer puts all the scan lines in one IDAT chunk.
    if (!s.width || !s.height || !s.sample_count ||
        std::uint64_t{s.width} * s.height > 400'000'000 ||
        static_cast<unsigned>(s.camera) >= cameras.size() ||
        static_cast<unsigned>(s.filter) >= filters.size() ||
        !(s.mask_transmission >= 0 && s.mask_transmission <= 1) ||
        !(s.aperture_um >= 0 && std::isfinite(s.aperture_um)) || !std::isfinite(s.focus_offset_um))
        throw std::invalid_argument("Invalid studio settings");
    return std::size_t{s.width} * s.height;
}

bool valid(const Box3& b) {
    const auto size = b.max - b.min;
    return !b.empty() && std::isfinite(dot(size, size));
}

// SplitMix64 gives each pixel and sample a separate sequence.
struct Random {
    std::uint64_t state;
    double next() {
        auto z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return static_cast<double>((z ^ (z >> 31)) >> 11) * 0x1p-53;
    }
    Vec3 disk() {
        const double r = std::sqrt(next());
        const double a = 6.283185307179586 * next();
        return {r * std::cos(a), r * std::sin(a), std::sqrt(1 - r * r)};
    }
};

struct Ray { Vec3 origin, direction; };

Ray primary(const StudioView& v, const StudioSettings& s, std::size_t i, Random& rng) {
    const double x = i % s.width + rng.next() - s.width * 0.5;
    const double y = i / s.width + rng.next() - s.height * 0.5;
    const auto p = v.centre_um + (v.right * x + v.down * y) * v.um_per_pixel;
    const auto lens = rng.disk() * s.aperture_um;
    const auto origin = p + v.towards_eye * v.distance_um + v.right * lens.x + v.down * lens.y;
    return {origin, unit(p + v.towards_eye * s.focus_offset_um - origin)};
}

struct Hit {
    double distance = std::numeric_limits<double>::infinity();
    Vec3 normal{};
    const Scene3DPrimitive* object = nullptr;
};

bool intersect(const Box3& b, const Ray& ray, Hit& h) {
    double near = 0, far = h.distance;
    Vec3 normal{};
    auto axis = [&](double lo, double hi, double p, double d, Vec3 n) {
        if (std::abs(d) < 1e-14) return p >= lo && p <= hi;
        double a = (lo - p) / d, z = (hi - p) / d;
        if (d < 0) std::swap(a, z);
        if (a > near) {
            near = a;
            normal = n * (d < 0 ? 1 : -1);
        }
        far = std::min(far, z);
        return near <= far;
    };
    const auto p = ray.origin, d = ray.direction;
    if (!axis(b.min.x, b.max.x, p.x, d.x, {1, 0, 0}) ||
        !axis(b.min.y, b.max.y, p.y, d.y, {0, 1, 0}) ||
        !axis(b.min.z, b.max.z, p.z, d.z, {0, 0, 1})) return false;
    h.distance = near;
    h.normal = normal;
    return true;
}

// Split the longest axis at its median. Keep the scene worker's geometry intact.
class Index {
    struct Node {
        Box3 bounds;
        std::size_t begin, end, right = 0;
    };
    std::vector<Node> nodes_;
    std::vector<const Scene3DPrimitive*> objects_;

    void build(std::size_t begin, std::size_t end, const StudioCancel& cancel) {
        const auto id = nodes_.size();
        Node node{{}, begin, end};
        for (auto i = begin; i < end; ++i) {
            if (cancel()) return;
            const auto& b = objects_[i]->bounds_um;
            if (!valid(b)) throw std::invalid_argument("Invalid object bounds");
            node.bounds.merge(b);
        }
        nodes_.push_back(node);
        if (end - begin <= 4) return;
        const auto size = node.bounds.max - node.bounds.min;
        auto centre = [size](const Box3& b) {
            const auto c = b.min + b.max;
            if (size.z > std::max(size.x, size.y)) return c.z;
            return size.x > size.y ? c.x : c.y;
        };
        const auto mid = std::midpoint(begin, end);
        std::nth_element(objects_.begin() + begin, objects_.begin() + mid, objects_.begin() + end,
                         [&](auto a, auto b) {
                             const double x = centre(a->bounds_um), y = centre(b->bounds_um);
                             return x == y ? a < b : x < y;
                         });
        build(begin, mid, cancel);
        nodes_[id].right = nodes_.size();
        build(mid, end, cancel);
    }

    void visit(std::size_t id, const Ray& ray, Hit& hit) const {
        const auto& node = nodes_[id];
        Hit limit = hit;
        if (!intersect(node.bounds, ray, limit)) return;
        if (node.right) {
            visit(id + 1, ray, hit);
            visit(node.right, ray, hit);
            return;
        }
        for (auto i = node.begin; i < node.end; ++i) {
            const auto* obj = objects_[i];
            Hit next = hit;
            if (!intersect(obj->bounds_um, ray, next) || next.distance < epsilon) continue;
            if (next.distance == hit.distance && hit.object && obj > hit.object) continue;
            const auto p = ray.origin + ray.direction * next.distance;
            if (obj->shape_2d && !point_in_shape({p.x, p.y}, *obj->shape_2d)) continue;
            hit = next;
            hit.object = obj;
        }
    }

    double mat_z_;
    double up_;

public:
    Index(const Scene3DGeometry& scene, StudioCamera camera, const StudioCancel& cancel) {
        up_ = camera == StudioCamera::Bottom ? -1 : 1;
        mat_z_ = up_ > 0 ? scene.board_bounds_um.min.z - 200 : scene.board_bounds_um.max.z + 200;
        for (const auto& obj : scene.primitives) {
            if (cancel()) return;
            objects_.push_back(&obj);
        }
        if (!objects_.empty()) build(0, objects_.size(), cancel);
    }

    Hit trace(const Ray& ray) const {
        Hit hit;
        if (ray.direction.z * up_ < 0) {
            const double t = (mat_z_ - ray.origin.z) / ray.direction.z;
            if (t > epsilon) hit = {t, {0, 0, up_}, nullptr};
        }
        if (!nodes_.empty()) visit(0, ray, hit);
        return hit;
    }
};

struct Surface {
    Vec3 colour;
    double specular;
};

Surface surface(Vec3 p, const Scene3DPrimitive* object, double transmission) {
    if (!object) {
        const double d = std::min(std::abs(std::remainder(p.x, 1000.0)),
                                  std::abs(std::remainder(p.y, 1000.0)));
        return {d < 45 ? Vec3{0.65, 0.76, 0.8} : Vec3{0.06, 0.095, 0.12}, 0};
    }
    const auto& id = object->selection;
    if (id.kind == GuiPcbKind::Pad || id.kind == GuiPcbKind::Via ||
        (id.kind == GuiPcbKind::Part && (id.reference.starts_with("SH") ||
                                         id.reference.starts_with("RF"))))
        return {{0.82, 0.84, 0.87}, 0.92};
    if (id.kind == GuiPcbKind::Part) return {{0.048, 0.052, 0.06}, 0.12};

    // The mask follows the raised copper supplied by the scene worker.
    const Vec3 base = id.kind == GuiPcbKind::Edge ? Vec3{0.07, 0.12, 0.055}
                                                  : Vec3{0.93, 0.48, 0.19};
    const Vec3 mask{0.012, 0.23, 0.085};
    return {mask * (1 - transmission) + base * transmission, 0.16};
}

Vec3 radiance(const Index& index, Ray ray, Random& rng, double transmission) {
    Vec3 weight{1, 1, 1};
    for (int bounce = 0; bounce < 5; ++bounce) {
        const Hit h = index.trace(ray);
        if (!std::isfinite(h.distance)) {
            const double light = std::max(0.0, dot(ray.direction, Vec3{-0.48, -0.36, 0.8}));
            return weight * (0.66 + 0.34 * std::abs(ray.direction.z) + 2.4 * std::pow(light, 12));
        }
        const auto p = ray.origin + ray.direction * h.distance;
        const auto material = surface(p, h.object, transmission);
        weight = product(weight, material.colour);
        const auto n = h.normal;
        const auto r = rng.disk();
        const auto tangent = std::abs(n.z) > 0.5 ? Vec3{1, 0, 0} : Vec3{0, 0, 1};
        const auto diffuse = tangent * r.x + cross(n, tangent) * r.y + n * r.z;
        if (rng.next() < material.specular) {
            const auto mirror = ray.direction - n * (2 * dot(n, ray.direction));
            ray.direction = unit(mirror + diffuse * 0.08);
        } else {
            ray.direction = diffuse;
        }
        ray.origin = p + n * epsilon;
    }
    return {};
}

}  // namespace

StudioView studio_view(const Box3& bounds, const StudioSettings& s) {
    pixels(s);
    if (!valid(bounds)) throw std::invalid_argument("Invalid board bounds");
    constexpr std::array<Vec3, 8> eyes{{
        {0, 1, 2}, {1, 1, 1}, {0, 0, 1}, {0, 0, -1},
        {0, 1, 0}, {1, 0, 0}, {0, -1, 0}, {-0.65, 1, 0.85}
    }};
    const Vec3 eye = unit(eyes[static_cast<unsigned>(s.camera)]);
    const Vec3 right = eye.z == 1 || eye.z == -1 ? Vec3{1, 0, 0} : unit(Vec3{eye.y, -eye.x, 0});
    const Vec3 down = cross(eye, right);
    const auto extent = bounds.max - bounds.min;
    auto span = [extent](Vec3 axis) {
        return dot(extent, {std::abs(axis.x), std::abs(axis.y), std::abs(axis.z)});
    };
    const double scale = 1.2 * std::max({span(right) / s.width, span(down) / s.height, 0.001});
    const double distance = std::sqrt(dot(extent, extent)) + 1000;
    if (s.focus_offset_um >= distance) throw std::invalid_argument("Invalid focus plane");
    return {bounds.min + extent * 0.5, right, down, eye, scale, distance};
}

namespace {

// Weight the neighbours by colour distance. Keep the input unchanged.
Vec3 local_filter(std::span<const Vec3> image, std::size_t i, int width, int height) {
    const int x = static_cast<int>(i) % width, y = static_cast<int>(i) / width;
    Vec3 sum{};
    double total = 0;
    for (int r = std::max(0, y - 1); r <= std::min(height - 1, y + 1); ++r) {
        for (int c = std::max(0, x - 1); c <= std::min(width - 1, x + 1); ++c) {
            const auto value = image[r * width + c];
            const auto delta = value - image[i];
            const double w = 1 / (1 + 80 * dot(delta, delta));
            sum = sum + value * w;
            total += w;
        }
    }
    return sum * (1 / total);
}

std::uint8_t channel(double x) {
    if (!std::isfinite(x)) throw std::runtime_error("Invalid studio colour");
    return static_cast<std::uint8_t>(255 * std::sqrt(std::clamp(x, 0.0, 1.0)) + 0.5);
}

}  // namespace

std::string StudioProgress::label() const {
    return std::to_string(frame ? frame->spp : 0) + " spp";
}

StudioRenderer::StudioRenderer(StudioGpu gpu, StudioOidn oidn, StudioGpu cpu)
    : gpu_(std::move(gpu)), cpu_(std::move(cpu)), oidn_(std::move(oidn)), worker_(&StudioRenderer::run, this) {}

StudioRenderer::~StudioRenderer() {
    {
        std::lock_guard lock(mutex_);
        ++generation_;
        stop_ = true;
    }
    ready_.notify_one();
    worker_.join();
}

void StudioRenderer::submit(std::shared_ptr<const Scene3DGeometry> geometry, StudioSettings settings) {
    if (!geometry) throw std::invalid_argument("Missing board geometry");
    studio_view(geometry->board_bounds_um, settings);
    {
        std::lock_guard lock(mutex_);
        ++generation_;
        pending_ = Job{std::move(geometry), settings};
        progress_ = {nullptr, true, {}};
    }
    ready_.notify_one();
}

void StudioRenderer::cancel() {
    std::lock_guard lock(mutex_);
    ++generation_;
    pending_.reset();
    progress_ = {};
}

StudioProgress StudioRenderer::progress() const {
    std::lock_guard lock(mutex_);
    return progress_;
}

void StudioRenderer::run() {
    for (;;) {
        std::unique_lock lock(mutex_);
        ready_.wait(lock, [&] { return stop_ || pending_; });
        if (stop_) return;
        const auto generation = generation_.load();
        auto job = std::move(*pending_);
        pending_.reset();
        lock.unlock();
        try {
            render(job, generation);
        } catch (const std::exception& error) {
            lock.lock();
            if (generation == generation_) progress_ = {nullptr, false, error.what()};
        }
    }
}

void StudioRenderer::render(const Job& job, std::uint64_t generation) {
    const StudioCancel cancelled = [&] { return generation != generation_; };
    const auto& scene = *job.geometry;
    const auto& s = job.settings;
    const auto view = studio_view(scene.board_bounds_um, s);
    const auto count = pixels(s);
    bool gpu = s.use_gpu && gpu_;
    std::optional<Index> index;
    std::vector<Vec3> sum(count), image(count);
    std::uint32_t spp = 0;
    while (spp < s.sample_count && !cancelled()) {
        if (gpu && !gpu_(scene, s, spp, image, cancelled)) {
            if (cancelled()) return;
            gpu = false;
            spp = 0;
            std::fill(sum.begin(), sum.end(), Vec3{});
            std::lock_guard lock(mutex_);
            if (!cancelled()) progress_.frame.reset();
            continue;
        }
        if (!gpu && cpu_) {
            if (!cpu_(scene, s, spp, image, cancelled)) {
                if (cancelled()) return;
                throw std::runtime_error("Studio CPU pass failed");
            }
        } else if (!gpu && !index) {
            index.emplace(scene, s.camera, cancelled);
        }
        for (std::size_t i = 0; i < count; ++i) {
            if (cancelled()) return;
            if (!gpu && !cpu_) {
                Random rng{s.seed ^ ((std::uint64_t{spp} << 32) | i)};
                const auto ray = primary(view, s, i, rng);
                image[i] = radiance(*index, ray, rng, s.mask_transmission);
            }
            sum[i] = sum[i] + image[i];
        }
        ++spp;
        // Publish powers of two and the last pass. Never feed a preview into the sum.
        if ((spp & (spp - 1)) && spp != s.sample_count) continue;
        for (std::size_t i = 0; i < count; ++i) {
            if (cancelled()) return;
            image[i] = sum[i] * (1.0 / spp);
        }
        auto frame = std::make_shared<StudioFrame>();
        frame->revision = scene.revision_id;
        frame->settings = s;
        frame->spp = spp;
        frame->used_gpu = gpu;
        frame->filter = s.filter;
        if (s.filter == StudioFilter::Oidn) {
            std::vector<Vec3> result;
            if (oidn_) result.resize(count);
            if (oidn_ && oidn_(s.width, s.height, image, result, cancelled)) {
                image.swap(result);
            } else {
                frame->filter = StudioFilter::Local;
                frame->oidn_fallback = true;
            }
        }
        if (cancelled()) return;
        frame->rgba.reserve(4 * count);
        for (std::size_t i = 0; i < count; ++i) {
            if (cancelled()) return;
            const auto c = frame->filter == StudioFilter::Local
                               ? local_filter(image, i, s.width, s.height) : image[i];
            frame->rgba.insert(frame->rgba.end(), {channel(c.x), channel(c.y), channel(c.z), 255});
        }
        std::lock_guard lock(mutex_);
        if (!cancelled()) progress_ = {std::move(frame), spp != s.sample_count, {}};
    }
}

void write_studio_still(const StudioFrame& frame, const std::filesystem::path& png) {
    const auto& s = frame.settings;
    auto extension = png.extension().string();
    for (auto& ch : extension) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (frame.spp != s.sample_count || frame.rgba.size() != pixels(s) * 4 ||
        static_cast<unsigned>(frame.filter) >= filters.size() || extension != ".png")
        throw std::invalid_argument("Use a complete frame and a .png path");
    std::string error;
    if (!gui_write_png_rgba(png.string(), s.width, s.height, frame.rgba.data(), s.width * 4, error))
        throw std::runtime_error(error);
    auto json = png;
    json.replace_extension(".json");
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.imbue(std::locale::classic());
    out.open(json, std::ios::binary);
    out << "{\n  \"revision\": " << frame.revision
        << ",\n  \"camera\": \"" << cameras[static_cast<unsigned>(s.camera)]
        << "\",\n  \"seed\": " << s.seed
        << ",\n  \"backend\": \"" << (frame.used_gpu ? "gpu" : "cpu")
        << "\",\n  \"filter\": \"" << filters[static_cast<unsigned>(frame.filter)]
        << "\",\n  \"width\": " << s.width
        << ",\n  \"height\": " << s.height
        << ",\n  \"sample_count\": " << frame.spp << "\n}\n";
    out.close();
}

}  // namespace kr
