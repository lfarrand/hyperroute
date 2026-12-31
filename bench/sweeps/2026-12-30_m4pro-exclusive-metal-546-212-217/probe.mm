// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include "kr/fdtd_accel.hpp"
#include "exact_raster.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <pthread/qos.h>
#include <sys/resource.h>
using namespace kr;
using Clock = std::chrono::steady_clock;

static double elapsed(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}
static long rss() {
    rusage u{};
    if (getrusage(RUSAGE_SELF, &u)) throw std::runtime_error("getrusage");
    return u.ru_maxrss;
}
template<class V> void dump(std::string name, const V& data, bool append = false) {
    std::ofstream f(name, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
    f.exceptions(std::ios::badbit | std::ios::failbit);
    f.write(reinterpret_cast<const char*>(data.data()), data.size() * sizeof(data[0]));
}

// Coupon and parallel plate line follow tests/test_fdtd_accel.cpp.
void field(int n, FdtdBackend backend, bool check) {
    FieldMesh m;
    m.pass = true;
    FdtdRequest r;
    FdtdOptions o;
    o.backend = backend;
    FdtdProfile p;
    if (!n) {
        m.y = m.z = {0, 250};
        m.conductors = {"SIG", "GND"};
        for (size_t i = 0; i < 25; ++i) m.x.push_back(250. * i);
        for (size_t i = 0; i < 24; ++i) {
            m.copper.push_back({i, 0, 0, 0, false});
            m.copper.push_back({i, 0, 1, 1, false});
        }
        FdtdPort port{{0, 0}, {1, 1}, FdtdDirection::positive_x, 12, {0, 1}, 50, {100},
                      {64e9, 96e9, FdtdLoss::conductivity}, {64e9, 80e9, 96e9}};
        r.magnetic_symmetry = {false, true, false};
        r.cpml[0] = 6;
        r.steps = r.step_limit = 800;
        auto result = run_fdtd_port(m, r, port, o, p).value();
        auto parity = compare_fdtd(solve_fdtd_port(m, r, port), result, {}, {});
        if (!parity.accepted() || parity.valid_bins != 3 || !result.converged)
            throw std::runtime_error("invalid S11");
        std::vector<std::complex<double>> bins;
        for (auto& b : result.bins) bins.push_back(b.s11.value());
        dump("s11", bins);
        std::cout << "{\"max_s11_diff\":" << parity.max_s11_error << "}";
        return;
    }
    for (int i = 0; i < n; ++i) m.x.push_back(i * 100.);
    for (int i = 0; i < (n == 9 ? 5 : n); ++i) m.y.push_back(i * 120.);
    for (int i = 0; i < (n == 9 ? 9 : n/2); ++i) m.z.push_back(i * (80. + i));
    m.layers.push_back({"core", "test", 170, 530, 4.2, 0});
    m.copper.push_back({2, 2, 3, 0, true});
    if (n != 9)
        for (size_t x = 3; x + 1 < m.x.size(); x += 2)
            for (size_t y = 1; y + 1 < m.y.size(); ++y)
                m.copper.push_back({x, y, 5, 0, y % 3 == 0});
    r.steps = r.step_limit = 16;
    r.cpml = {2, 1, 2};
    r.initial = {{{4, 2, 4, FdtdSite::Ez}, 1.0}, {{3, 1, 2, FdtdSite::Hy}, -0.002}};
    r.probes = {r.initial[0].site, r.initial[1].site, {1, 1, 1, FdtdSite::Hx}};
    auto solve = [&](const FdtdRequest& request) {
        auto result = run_fdtd(m, request, o, p);
        if (!result || !result->complete || result->steps != 16) throw std::runtime_error("field refusal");
        return std::move(*result);
    };
    auto save = [](const std::string& file, const FdtdResult& x) {
        dump(file, x.fields);
        for (auto& v : x.traces) dump(file, v, true);
        for (auto& e : x.energy) dump(file, std::array{e.joules}, true);
    };
    if (check) {
        auto zero = r, dirty = r;
        zero.initial.clear();
        dirty.initial[0].value = -3;
        save("zero", solve(zero));
        save("dirty", solve(dirty));
        save("again", solve(zero));
        solve(dirty);
    }
    const auto start = Clock::now();
    auto x = solve(r);
    double seconds = elapsed(start);
    std::cout << "{\"seconds\":" << seconds << ",\"rss\":" << rss()
              << ",\"metal_bytes\":" << p.peak_device << ",\"host_bytes\":" << p.peak_host
              << ",\"vector_pairs\":" << p.vector_pairs << ",\"setup\":" << p.setup_s
              << ",\"transfer\":" << p.transfer_s << ",\"update\":" << p.update_s
              << ",\"uploaded\":" << p.uploaded << ",\"downloaded\":" << p.downloaded << "}";
    save("field", x);
}

void raster_case(const char* file, bool metal) {
    using namespace kr::raster;
    std::ifstream f(file);
    int nx, ny, layers, pitch;
    f >> nx >> ny >> layers >> pitch;
    struct Pad { int layer, x, y, w, h; };
    std::vector<Pad> pads;
    Pad pad;
    while (f >> pad.layer >> pad.x >> pad.y >> pad.w >> pad.h) pads.push_back(pad);
    if (!f.eof() || pads.empty()) throw std::runtime_error("fixture");
    struct Plane {
        Mask occupancy, zone;
        Islands labels;
        Table<uint64_t> distance;
    };
    Audit a;
    a.request_metal = metal;
    double stamp = 0, zone = 0, label = 0, distance = 0;
    const int n = nx * ny;
    const auto start = Clock::now();
    std::vector<Plane> out(layers);
    for (int l = 0; l < layers; ++l) {
        auto t = Clock::now();
        auto& o = out[l];
        o.occupancy.resize(n);
        Mask seeds(n);
        for (auto [layer, x, y, w, h] : pads) {
            if (layer != l) continue;
            int u = std::clamp((x + pitch/2)/pitch, 0, nx-1);
            int v = std::clamp((y + pitch/2)/pitch, 0, ny-1);
            seeds[v*nx + u] = 1;
            int x0 = std::max(0, (x-w-200)/pitch), y0 = std::max(0, (y-h-200)/pitch);
            int dx = std::min(nx, (x+w+200)/pitch+1)-x0;
            int dy = std::min(ny, (y+h+200)/pitch+1)-y0;
            if (dx <= 0 || dy <= 0) continue;
            Grid window{dx, dy, {double(x0*pitch), double(y0*pitch)}, double(pitch)};
            auto m = mask(a, window, Shape::rect(x-w, y-h, x+w, y+h), Test::Clearance, 200);
            for (int j = 0; j < dy; ++j)
                for (int i = 0; i < dx; ++i)
                    o.occupancy[(j+y0)*nx+i+x0] |= m[j*dx+i];
        }
        stamp += elapsed(t);
        t = Clock::now();
        const double w = (nx-1)*pitch, h = (ny-1)*pitch;
        auto polygon = Shape::polygon({{0,0},{w,0},{w,h},{w/2,h},{w/2,h/2},{w/4,h/2},{w/4,h},{0,h}},
                                      {{{w/8,h/8},{w/4,h/8},{w/4,h/4},{w/8,h/4}}});
        o.zone = mask(a, {nx, ny, {}, double(pitch)}, polygon, Test::Ring);
        Mask surviving(n);
        for (int i = 0; i < n; ++i) surviving[i] = o.zone[i] && !o.occupancy[i];
        zone += elapsed(t);
        t = Clock::now();
        o.labels = islands(a, nx, ny, surviving);
        label += elapsed(t);
        t = Clock::now();
        o.distance = edt(a, nx, ny, seeds);
        distance += elapsed(t);
    }
    double seconds = elapsed(start);
    if (metal && (a.cpu_cells || !a.stamps || !a.zones || !a.labels || !a.distances))
        throw std::runtime_error("raster fallback");
    std::cout << "{\"seconds\":" << seconds << ",\"rss\":" << rss()
              << ",\"stamp_s\":" << stamp << ",\"zone_s\":" << zone
              << ",\"labels_s\":" << label << ",\"edt_s\":" << distance
              << ",\"cpu_cells\":" << a.cpu_cells << ",\"metal_stamps\":" << a.stamps
              << ",\"metal_zones\":" << a.zones << ",\"metal_labels\":" << a.labels
              << ",\"metal_edt\":" << a.distances << "}";
    for (int i = 0; i < layers; ++i) {
        auto& o = out[i];
        dump("occupancy", o.occupancy, i);
        dump("zone", o.zone, i);
        dump("labels", o.labels.ids, i);
        dump("edt", o.distance, i);
    }
}

int main(int argc, char** argv) {
    @autoreleasepool {
        if (pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) ||
            qos_class_self() != QOS_CLASS_USER_INTERACTIVE) return 1;
        std::cout.precision(17);
        if (argc == 1) {
            auto d = MTLCreateSystemDefaultDevice();
            auto t = d.maxThreadsPerThreadgroup;
            std::cout << "{\"device\":\"" << d.name.UTF8String << "\",\"unified\":" << int(d.hasUnifiedMemory)
                      << ",\"max_buffer\":" << d.maxBufferLength << ",\"max_threads_xyz\":["
                      << t.width << "," << t.height << "," << t.depth << "],\"thermal\":"
                      << NSProcessInfo.processInfo.thermalState << "}";
        } else if (std::string(argv[1]) == "raster") {
            raster_case(argv[2], *argv[3] == 'B');
        } else {
            field(std::stoi(argv[2]), *argv[3] == 'A' ? FdtdBackend::reference :
                  *argv[3] == 'B' ? FdtdBackend::planes : FdtdBackend::metal, argc > 4);
        }
    }
}
