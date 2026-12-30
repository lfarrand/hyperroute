// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/nvidia_cuda_squeeze.hpp"
#include "sparse_lu.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <memory>

namespace kr::gpu::cq {
namespace {
template <class F> F symbol(void* handle, const char* name) {
    return handle ? reinterpret_cast<F>(dlsym(handle, name)) : nullptr;
}

using Library = std::shared_ptr<void>;

Library open_lib(const char* path) {
    return {dlopen(path, RTLD_NOW | RTLD_LOCAL), [](void* h) {
                if (h) dlclose(h);
            }};
}

bool provides(const char* lib, const char* name) {
    auto h = open_lib(lib);
    return h && dlsym(h.get(), name);
}

bool pci_gpu() {
    std::error_code ec;
    for (auto& entry : std::filesystem::directory_iterator("/sys/bus/pci/devices", ec)) {
        std::string vendor, type;
        std::ifstream(entry.path() / "vendor") >> vendor;
        std::ifstream(entry.path() / "class") >> type;
        if (vendor == "0x10de" && type.starts_with("0x03")) return true;
    }
    return false;
}

double norm(std::span<const double> values) {
    double result = 0;
    for (double v : values) {
        if (!std::isfinite(v)) return INFINITY;
        result = std::max(result, std::abs(v));
    }
    return result;
}

using Wide = __int128;

float outward(Wide coordinate, int direction) {
    // Integer safety margin is applied before conversion, even at INT64_MIN.
    return std::nextafter(static_cast<float>(coordinate + direction), direction * INFINITY);
}

bool close(const Box& a, const Box& b, Wide d) {
    auto dx = std::max({Wide(0), Wide(a.left) - b.right, Wide(b.left) - a.right});
    auto dy = std::max({Wide(0), Wide(a.bottom) - b.top, Wide(b.bottom) - a.top});
    // Bound both differences before squaring. The sum fits signed 128 bits.
    return dx <= d && dy <= d && dx * dx + dy * dy <= d * d;
}
} // namespace

CudaCaps probe_cuda() {
    CudaCaps c;
    auto driver = open_lib("libcuda.so.1");
    auto init = symbol<int (*)(unsigned)>(driver.get(), "cuInit");
    auto device = symbol<int (*)(int*, int)>(driver.get(), "cuDeviceGet");
    auto attr = symbol<int (*)(int*, int, int)>(driver.get(), "cuDeviceGetAttribute");
    int result = init ? init(0) : -1;
    if (result == 100 || (!driver && !pci_gpu())) return c;
    c.status = Status::DriverAbsent;
    int id = 0, major = 0, minor = 0, tensor = 0;
    if (result || !device || !attr || device(&id, 0) || attr(&major, 75, id) || attr(&minor, 76, id))
        return c;
    c.sm = major * 10 + minor;
    auto runtime = open_lib("libcudart.so.12");
    if (!runtime) runtime = open_lib("libcudart.so.13");
    auto count = symbol<int (*)(int*)>(runtime.get(), "cudaGetDeviceCount");
    int n = 0;
    if (!count || count(&n) || !n) return c;
    c.status = c.sm >= 80 ? Status::Ready : Status::CapabilityUnsupported;
    if (c.status != Status::Ready) return c;
    c.graphs = dlsym(runtime.get(), "cudaGraphExecUpdate") && dlsym(runtime.get(), "cudaGraphLaunch");
    c.tma = c.sm >= 90 && !attr(&tensor, 127, id) && tensor;
    c.optix = provides("libnvoptix.so.1", "optixQueryFunctionTable");
    c.cudss = provides("libcudss.so.0", "cudssExecute");
    c.amgx = provides("libamgxsh.so", "AMGX_solver_solve");
    return c;
}

bool System::valid() const {
    if (b.empty() || b.size() > 250000 || row.size() != b.size() + 1 || row.front() != 0 ||
        a.size() != col.size() || a.size() > 4000000 || row.back() != int(a.size()) ||
        !std::isfinite(norm(a)) || !std::isfinite(norm(b)))
        return false;
    for (unsigned i = 0; i < b.size(); ++i) {
        if (row[i + 1] < row[i] || row[i + 1] > row.back()) return false;
        int last = -1;
        for (int k = row[i]; k < row[i + 1]; ++k) {
            if (col[k] <= last || col[k] >= int(b.size())) return false;
            last = col[k];
        }
    }
    return true;
}

std::vector<double> System::residual(std::span<const double> x) const {
    if (!valid() || x.size() != b.size()) return {};
    auto r = b;
    for (unsigned i = 0; i < b.size(); ++i) {
        double ax = 0;
        for (int k = row[i]; k < row[i + 1]; ++k) ax += a[k] * x[col[k]];
        r[i] -= ax;
    }
    return r;
}

double System::relative(std::span<const double> defect) const {
    if (defect.empty() || defect.size() != b.size()) return INFINITY;
    double scale = norm(b);
    return norm(defect) / (scale ? scale : 1.);
}

Solution cpu_lu(const System& s, Status reason) {
    if (!s.valid()) return {};
    try {
        SpiceCsc<double> m(s.b.size(), [&](auto stamp) {
            for (unsigned i = 0; i < s.b.size(); ++i)
                for (int k = s.row[i]; k < s.row[i + 1]; ++k) stamp(i, s.col[k], s.a[k]);
        });
        auto x = SpiceSparseLU<double>().solve(m, s.b, 0);
        double error = s.relative(s.residual(x));
        if (error <= 1e-12) return {reason, std::move(x), error};
    } catch (const std::runtime_error&) {
        // A singular or non-converged reference cannot certify any accelerator.
    }
    return {Status::Accuracy, {}, INFINITY};
}

Solution verify_solution(const System& s, std::vector<double> candidate) {
    auto reference = cpu_lu(s, Status::Accuracy);
    if (reference.x.empty()) return reference;
    double error = s.relative(s.residual(candidate));
    if (error > 1e-12 || !std::isfinite(norm(candidate))) return reference;
    // A small backward error alone can mask a large forward error on a
    // nearly singular system. Also compare with the authoritative solve.
    double deviation = 0;
    for (std::size_t i = 0; i < candidate.size(); ++i)
        deviation = std::max(deviation, std::abs(candidate[i] - reference.x[i]));
    if (deviation > 1e-12 * std::max(1., norm(reference.x))) return reference;
    return {Status::Ready, std::move(candidate), error};
}

Clearance Broadphase::query(std::span<const Box> boxes, std::int64_t distance) {
    if (distance < 0 || boxes.size() > UINT_MAX) return {};
    for (auto b : boxes) {
        if (b.left > b.right || b.bottom > b.top) return {};
    }
    bool refit = built_ && boxes.size() == bounds_.size();
    bounds_.resize(boxes.size());
    for (unsigned i = 0; i < boxes.size(); ++i) {
        auto b = boxes[i];
        bounds_[i] = {outward(Wide(b.left) - distance, -1), outward(Wide(b.bottom) - distance, -1), -1,
                      outward(Wide(b.right) + distance, 1), outward(Wide(b.top) + distance, 1),     1};
    }
    std::vector<Pair> candidates;
    built_ = false;
    if (traverse_ && !boxes.empty()) {
        try {
            built_ = traverse_(bounds_, refit, candidates);
        } catch (const std::exception&) {
            candidates.clear();
        }
    }
    for (auto& [i, j] : candidates)
        if (i > j) std::swap(i, j);
    std::sort(candidates.begin(), candidates.end());
    Clearance out{built_ ? Status::Ready : (traverse_ ? Status::ExecutionFailed : unavailable_), {}};
    for (unsigned i = 0; i < boxes.size(); ++i) {
        for (unsigned j = i + 1; j < boxes.size(); ++j) {
            if (!close(boxes[i], boxes[j], distance)) continue;
            out.pairs.emplace_back(i, j);
            if (built_ && !std::binary_search(candidates.begin(), candidates.end(), Pair{i, j})) ++out.missed;
        }
    }
    if (out.missed) out.status = Status::Accuracy;
    return out;
}

Cuda::Cuda(const std::string& path) : caps_(probe_cuda()) {
    if (caps_.status == Status::Ready && path.starts_with('/'))
        module_ = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
}

Cuda::~Cuda() {
    if (module_) dlclose(module_);
}

Status Cuda::unavailable() const {
    if (caps_.status != Status::Ready) return caps_.status;
    return module_ ? Status::CapabilityUnsupported : Status::RuntimeProviderAbsent;
}

Wave Cuda::route(std::span<const unsigned> initial, unsigned width, unsigned waves) const {
    if (!width || initial.empty() || initial.size() % width || initial.size() > INT_MAX || !waves) return {};
    Wave out{{initial.begin(), initial.end()}, 0, unavailable()};
    using Run = bool (*)(unsigned*, unsigned, unsigned, unsigned, unsigned*);
    auto run = symbol<Run>(module_, "kr_cq_route");
    auto next = out.cost;
    for (unsigned w = 0; w < waves; ++w) {
        for (unsigned i = 0; i < initial.size(); ++i) {
            unsigned v = out.cost[i];
            auto relax = [&](unsigned j) {
                if (out.cost[j] < v) v = out.cost[j] + 1;
            };
            if (i % width) relax(i - 1);
            if ((i + 1) % width) relax(i + 1);
            if (i >= width) relax(i - width);
            if (i + width < initial.size()) relax(i + width);
            next[i] = v;
        }
        next.swap(out.cost);
    }
    out.winner = std::min_element(out.cost.begin(), out.cost.end()) - out.cost.begin();
    if (caps_.graphs && run) {
        std::copy(initial.begin(), initial.end(), next.begin());
        unsigned winner = UINT_MAX;
        out.status = !run(next.data(), next.size(), width, waves, &winner) ? Status::ExecutionFailed
                     : next == out.cost && winner == out.winner            ? Status::Ready
                                                                           : Status::Accuracy;
    }
    return out;
}

Newton Cuda::transient(std::span<const double> drive, unsigned nodes, unsigned iterations) const {
    if (!nodes || drive.empty() || drive.size() % nodes || drive.size() > INT_MAX || !iterations ||
        !std::isfinite(norm(drive)))
        return {};
    Newton out{std::vector<double>(nodes), 0, unavailable()};
    for (unsigned t = 0; t < drive.size(); t += nodes) {
        auto old = out.volts;
        for (unsigned j = 0; j < iterations; ++j) {
            out.defect = 0;
            for (unsigned i = 0; i < nodes; ++i) {
                auto& v = out.volts[i];
                double r = (2 * v + v * v * v) - (drive[t + i] + old[i]);
                out.defect += std::abs(r);
                v -= r / (2 + 3 * v * v);
            }
        }
    }
    if (!std::isfinite(out.defect) || !std::isfinite(norm(out.volts))) return {};
    using Run = bool (*)(const double*, unsigned, unsigned, unsigned, double*, double*);
    auto run = symbol<Run>(module_, "kr_cq_newton");
    if (caps_.graphs && run) {
        std::vector<double> v(nodes);
        double defect = 0;
        out.status = !run(drive.data(), drive.size(), nodes, iterations, v.data(), &defect)
                         ? Status::ExecutionFailed
                     : v == out.volts && defect == out.defect ? Status::Ready
                                                              : Status::Accuracy;
    }
    return out;
}

Status Cuda::stencil(std::span<const Tile> in, std::span<Tile> out) const {
    if (in.empty() || in.size() != out.size() || in.size() > INT_MAX) return Status::InvalidInput;
    std::vector<Tile> reference(in.begin(), in.end());
    for (unsigned k = 0; k < in.size(); ++k) {
        const auto& a = in[k];
        for (unsigned i = 0; i < 512; ++i) {
            if (!(i % 8) || i % 8 == 7 || !(i / 8 % 8) || i / 8 % 8 == 7 || i < 64 || i >= 448) continue;
            reference[k][i] =
                a[i] + 0.125 * (a[i - 1] + a[i + 1] + a[i - 8] + a[i + 8] + a[i - 64] + a[i + 64] - 6 * a[i]);
        }
    }
    using Run = bool (*)(const double*, double*, unsigned);
    auto run = symbol<Run>(module_, "kr_cq_tile");
    auto status = unavailable();
    if (caps_.tma && run) {
        status = !run(in.front().data(), out.front().data(), in.size())        ? Status::ExecutionFailed
                 : std::memcmp(out.data(), reference.data(), out.size_bytes()) ? Status::Accuracy
                                                                               : Status::Ready;
    }
    if (status != Status::Ready) std::copy(reference.begin(), reference.end(), out.begin());
    return status;
}

Solution Cuda::solve(const System& s, Solver solver) const {
    if (!s.valid()) return {};
    using Run = bool (*)(int, const int*, const int*, const double*, const double*, double*);
    auto run = symbol<Run>(module_, solver == Solver::CuDSS  ? "kr_cq_cudss"
                                    : solver == Solver::AmgX ? "kr_cq_amgx"
                                                             : "kr_cq_tensor");
    bool enabled = solver == Solver::CuDSS  ? caps_.cudss
                   : solver == Solver::AmgX ? caps_.amgx
                                            : s.b.size() == 8;
    if (!run || !enabled) return cpu_lu(s, unavailable());
    std::vector<double> x(s.b.size());
    if (!run(x.size(), s.row.data(), s.col.data(), s.a.data(), s.b.data(), x.data()))
        return cpu_lu(s, Status::ExecutionFailed);
    return verify_solution(s, std::move(x));
}

Broadphase Cuda::optix(const std::string& ptx) const {
    using Create = void* (*)(const char*);
    using Run = bool (*)(void*, const float*, unsigned, bool, unsigned char*);
    auto create = symbol<Create>(module_, "kr_cq_optix_create");
    auto run = symbol<Run>(module_, "kr_cq_optix_query");
    auto destroy = symbol<void (*)(void*)>(module_, "kr_cq_optix_destroy");
    if (!caps_.optix || !create || !run || !destroy || ptx.empty()) return Broadphase({}, unavailable());
    // Pin the module while the traversal object outlives the dispatch handle.
    Dl_info info{};
    if (!dladdr(reinterpret_cast<void*>(create), &info)) return Broadphase{};
    auto pin = open_lib(info.dli_fname);
    if (!pin) return Broadphase{};
    auto state = Library(create(ptx.c_str()), [pin, destroy](void* h) {
        if (h) destroy(h);
    });
    return Broadphase([state, run](std::span<const Bounds> bounds, bool refit, std::vector<Pair>& hits) {
        auto n = bounds.size();
        if (!state || n > 16384) return false;
        std::vector<unsigned char> mask(n * n);
        if (!run(state.get(), bounds.front().data(), n, refit, mask.data())) return false;
        for (unsigned i = 0; i < n; ++i)
            for (unsigned j = i + 1; j < n; ++j)
                if (mask[i * n + j] || mask[j * n + i]) hits.emplace_back(i, j);
        return true;
    });
}
} // namespace kr::gpu::cq
