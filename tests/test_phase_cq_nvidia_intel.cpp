// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Standalone C++20. Link both squeeze sources, sparse_lu.cpp, Vulkan,
// shaderc, libdl and libcrypto. Pass --live to require the ADL-N checks.
#include "kr/intel_gpu_npu_squeeze.hpp"
#include <openssl/sha.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <climits>
#include <iomanip>
#include <iostream>
#include <stdexcept>

using namespace kr::gpu::cq;
#define CHECK(condition)                                                                                     \
    do {                                                                                                     \
        if (!(condition)) throw std::runtime_error(#condition);                                              \
    } while (false)

#ifdef KR_CQ_FAULT_LIBRARY
// Build this test TU separately as a private shared library. Alias it to
// the probed driver/provider sonames in a test-only loader directory.
// Never link these symbols into the test executable or deploy this library.
extern "C" {
int cuInit(unsigned) { return std::getenv("CQ_BAD_DRIVER") ? 35 : 0; }

int cuDeviceGet(int* id, int) {
    *id = 0;
    return 0;
}

int cuDeviceGetAttribute(int* v, int kind, int) {
    *v = kind == 75 ? (std::getenv("CQ_OLD_SM") ? 7 : 9) : kind == 127;
    return 0;
}

int cudaGetDeviceCount(int* n) {
    *n = 1;
    return 0;
}

void cudaGraphExecUpdate() {}

void cudaGraphLaunch() {}

void optixQueryFunctionTable() {}

void cudssExecute() {}

void AMGX_solver_solve() {}

bool kr_cq_route(unsigned*, unsigned, unsigned, unsigned, unsigned*) { return true; }

bool kr_cq_newton(const double*, unsigned, unsigned, unsigned, double*, double*) { return false; }

bool kr_cq_tile(const double*, double*, unsigned) { return true; }

bool kr_cq_cudss(int, const int*, const int*, const double*, const double*, double*) { return true; }

bool kr_cq_amgx(int, const int*, const int*, const double*, const double*, double*) { return false; }

void* kr_cq_optix_create(const char*) { return new bool(false); }

void kr_cq_optix_destroy(void* ptr) { delete static_cast<bool*>(ptr); }

bool kr_cq_optix_query(void* state, const float*, unsigned n, bool refit, unsigned char* mask) {
    auto& built = *static_cast<bool*>(state);
    if (refit != built || n != 2) return false;
    if (!refit) mask[1] = 1;
    built = true;
    return true;
}

struct Devices {
    char** names;
    std::size_t size;
};

int ov_core_create(void** core) {
    *core = new int(0);
    return 0;
}

void ov_core_free(void* core) { delete static_cast<int*>(core); }

int ov_core_get_available_devices(const void*, Devices* d) {
    static char npu[] = "NPU";
    static char* names[] = {npu};
    *d = {names, 1};
    return 0;
}

void ov_available_devices_free(Devices*) {}

void ov_core_compile_model() {}
}
#else
namespace {
System chain(int n, double shunt, double conductance) {
    System s{{0}, {}, {}, {}};
    for (int i = 0; i < n; ++i) {
        auto stamp = [&](int j, double value) {
            s.col.push_back(j);
            s.a.push_back(value);
        };
        if (i) stamp(i - 1, -conductance);
        stamp(i, shunt + conductance * ((i > 0) + (i + 1 < n)));
        if (i + 1 < n) stamp(i + 1, -conductance);
        s.row.push_back(s.a.size());
        s.b.push_back((1 + i % 7) * 0.0031);
    }
    return s;
}

void check_system() {
    auto s = chain(3, 2, 1);
    auto cpu = cpu_lu(s, Status::DriverAbsent);
    CHECK(cpu.x.size() == 3 && cpu.error <= 1e-12);
    CHECK(verify_solution(s, cpu.x).status == Status::Ready);
    cpu.x[0] += 1e-5;
    auto repaired = verify_solution(s, cpu.x);
    CHECK(repaired.status == Status::Accuracy && repaired.x != cpu.x && repaired.error <= 1e-12);
    CHECK(verify_solution(s, {NAN, 0, 0}).status == Status::Accuracy);
    CHECK(verify_solution(s, {}).status == Status::Accuracy);
    System sensitive{{0, 1, 2}, {0, 1}, {1., 1e-14}, {1., 1e-14}};
    CHECK(verify_solution(sensitive, {1., 0.}).status == Status::Accuracy);
    CHECK(verify_solution({{0, 1}, {0}, {0}, {1}}, {1}).x.empty());
    CHECK(verify_solution({{0, 1}, {0}, {1}, {0}}, {0}).error == 0);
    s.col[0] = -1;
    CHECK(!s.valid());
    s.col[0] = 0;
    s.row[1] = INT_MAX;
    CHECK(!s.valid() && cpu_lu(s, Status::Accuracy).x.empty());
    CHECK(!System{}.valid());
}

void clearance() {
    std::vector<Box> boxes{{0, 0, 1, 1},
                           {4, 5, 8, 10},
                           {4, 6, 9, 9},
                           {INT64_MIN, 0, INT64_MIN, 0},
                           {INT64_MAX, 0, INT64_MAX, 0},
                           {INT64_MAX - 5, 0, INT64_MAX - 5, 0}};
    Broadphase cpu;
    CHECK(!cpu.query(boxes, -1).pairs.size());
    CHECK(cpu.query(std::array{Box{1, 0, 0, 1}}, 2).status == Status::InvalidInput);
    Broadphase throwing([](auto, bool, auto&) -> bool { throw std::runtime_error("device lost"); });
    auto expected = cpu.query(boxes, 5).pairs;
    auto fallback = throwing.query(boxes, 5);
    CHECK(fallback.status == Status::ExecutionFailed && fallback.pairs == expected);
    CHECK((expected == std::vector<Pair>{{0, 1}, {1, 2}, {4, 5}}));
    CHECK(cpu.bounds()[3][0] < float(INT64_MIN) && cpu.bounds()[4][3] > float(INT64_MAX));
    CHECK(cpu.query(boxes, INT64_MAX).pairs.size() < 15);
    for (int i = 0; i < 700; ++i) {
        std::int64_t x = (1LL << 45) + i * 7, y = (i % 3) * 4;
        boxes.push_back({x, y, x + 4, y + 1});
    }
    bool updating = false, omit = false, fail = false;
    Broadphase bvh([&](std::span<const Bounds> a, bool refit, std::vector<Pair>& hits) {
        CHECK(refit == updating);
        for (unsigned i = 0; i < a.size(); ++i)
            for (unsigned j = 0; j < i; ++j)
                if (a[i][0] <= a[j][3] && a[j][0] <= a[i][3] && a[i][1] <= a[j][4] && a[j][1] <= a[i][4] &&
                    !(omit && i == 1 && j == 0))
                    hits.emplace_back(i, j);
        return !fail;
    });
    const Bounds* previous = nullptr;
    for (int pass = 0; pass < 4; ++pass) {
        auto result = bvh.query(boxes, 5);
        CHECK(result.pairs == cpu.query(boxes, 5).pairs);
        CHECK(result.missed == unsigned(omit && !fail));
        CHECK(result.status == (fail ? Status::ExecutionFailed : omit ? Status::Accuracy : Status::Ready));
        if (!pass) {
            previous = bvh.bounds().data();
            updating = omit = true;
            boxes.back().left -= 2;

        } else if (pass == 1) {
            CHECK(previous == bvh.bounds().data());
            fail = true;
        } else {
            updating = fail = omit = false;
            boxes.pop_back();
        }
    }
    std::cout << "Class B stress and injected omission repaired, 0 missed pairs published\n";
}

void cuda_tests(const std::string& module) {
    auto caps = probe_cuda();
    std::cout << "CUDA status " << int(caps.status) << " sm " << caps.sm << "\n";
    Cuda cuda(module);
    std::array<unsigned, 6> start{0, UINT_MAX, 99, 99, UINT_MAX, 0};
    auto w = cuda.route(start, 3, 2);
    CHECK((w.cost == std::vector<unsigned>{0, 1, 1, 1, 1, 0}) && w.winner == 0);
    CHECK(cuda.route(start, 4, 1).cost.empty());
    auto t = cuda.transient(std::array{3., -3., 2., -2.}, 2, 12);
    CHECK((t.volts == std::vector<double>{1., -1.}) && t.defect == 0);
    CHECK(cuda.transient({}, 0, 1).volts.empty());
    CHECK(cuda.transient(std::array{1e250}, 1, 3).volts.empty());
    std::array<Tile, 2> in{}, out{};
    in[1][73] = 8;
    in[0][0] = 3;
    CHECK(cuda.stencil(in, {}) == Status::InvalidInput);
    auto status = cuda.stencil(in, out);
    CHECK(out[0][0] == 3 && out[1][73] == 2 && out[1][74] == 1);
    for (auto solver : {Solver::CuDSS, Solver::AmgX, Solver::Tensor8}) {
        auto solution = cuda.solve(chain(8, 2., 1.), solver);
        CHECK(solution.x.size() == 8 && solution.error <= 1e-12);
        if (caps.status != Status::Ready) CHECK(solution.status == caps.status);
    }
    CHECK(cuda.solve({}, Solver::AmgX).x.empty());
    auto bvh = cuda.optix("invalid PTX");
    auto contact = bvh.query(std::array{Box{}, Box{}}, 0);
    CHECK(contact.pairs.size() == 1);
    if (caps.status != Status::Ready) CHECK(contact.status == caps.status);
    if (caps.status != Status::Ready)
        CHECK(w.status == caps.status && t.status == caps.status && status == caps.status);
}

void faults(const std::string& module) {
    std::cout << "Injected driver and provider faults (no hardware claims)\n";
    setenv("CQ_BAD_DRIVER", "1", 1);
    CHECK(probe_cuda().status == Status::DriverAbsent);
    unsetenv("CQ_BAD_DRIVER");
    setenv("CQ_OLD_SM", "1", 1);
    CHECK(probe_cuda().status == Status::CapabilityUnsupported);
    unsetenv("CQ_OLD_SM");
    auto caps = probe_cuda();
    CHECK(caps.status == Status::Ready && caps.tma && caps.optix && caps.cudss && caps.amgx);
    Cuda gpu(module);
    CHECK(gpu.route(std::array{1u, 9u}, 2, 1).status == Status::Accuracy);
    CHECK(gpu.transient(std::array{1.}, 1, 3).status == Status::ExecutionFailed);
    std::array<Tile, 1> input{}, out{};
    input[0][0] = 2;
    CHECK(gpu.stencil(input, out) == Status::Accuracy && out == input);
    auto s = chain(8, 2, 1);
    CHECK(gpu.solve(s, Solver::CuDSS).status == Status::Accuracy);
    CHECK(gpu.solve(s, Solver::AmgX).status == Status::ExecutionFailed);
    auto bvh = Cuda(module).optix("test");
    std::array<Box, 2> boxes{};
    CHECK(bvh.query(boxes, 1).status == Status::Ready);
    auto recovered = bvh.query(boxes, 1);
    CHECK(recovered.status == Status::Accuracy && recovered.missed == 1 && recovered.pairs.size() == 1);
    std::array<std::int8_t, 1> x{2};
    auto wrong = [](auto, auto, auto, auto y) {
        y[0] = 999;
        return "CPU";
    };
    CHECK(project(x, x, true, wrong).values.empty());
    CHECK(project(x, x, false, wrong).values.at(0) == 4);
    CHECK(project(x, x, true, [](auto, auto, auto, auto) -> std::string {
              throw std::runtime_error("device lost");
          }).values.empty());
    CHECK(project(x, x, true, [](auto name, auto, auto, auto y) {
              y[0] = 4;
              return std::string(name);
          }).used_npu);
}

void npu() {
    std::array<std::int8_t, 2> input{-3, 7};
    std::array<std::int8_t, 4> weights{2, 4, -7, 3};
    auto strict = project(input, weights, true);
    CHECK(!strict.used_npu && strict.values.empty());
    CHECK(strict.status == Status::HardwareAbsent || strict.status == Status::RuntimeProviderAbsent);
    auto optional = project(input, weights, false);
    CHECK((optional.values == std::vector<std::int32_t>{22, 42}) && !optional.used_npu);
    CHECK(project({}, weights, true).status == Status::InvalidInput);
    std::cout << "NPU strict refusal "
              << (strict.status == Status::HardwareAbsent ? "HardwareAbsent" : "RuntimeProviderAbsent")
              << "\n";
}

void parity(Intel& gpu, bool ballot) {
    constexpr unsigned count = 32771;
    std::array<unsigned char, SHA256_DIGEST_LENGTH> baseline{};
    for (int pass = 0; pass < 5; ++pass) {
        auto allocation = gpu.prices(count + (count + 15) / 16 + 1);
        CHECK(!allocation.empty());
        std::fill(allocation.begin(), allocation.end(), 0xffffffffu);
        auto cells = gpu.prices(count);
        CHECK(cells.size() == count);
        std::vector<unsigned> expected((count + 15) / 16);
        for (unsigned i = 0; i < count; ++i) {
            cells[i] = ((i * 2654435761u) ^ (i >> 3)) % 97;
            if (cells[i] > 41) expected[i / 16] |= 1u << (i % 16);
        }
        auto masks = gpu.congested(41);
        CHECK(gpu.observed_width() == (ballot ? 16u : 0u));
        CHECK(std::equal(expected.begin(), expected.end(), masks.begin(), masks.end()));
        std::array<unsigned char, SHA256_DIGEST_LENGTH> digest{};
        SHA256(reinterpret_cast<const unsigned char*>(masks.data()), masks.size_bytes(), digest.data());
        if (!pass) baseline = digest;
        CHECK(digest == baseline);
    }
    std::cout << "width " << gpu.observed_width() << " 0 mismatches, 5/5 SHA-256 ";
    for (auto byte : baseline) std::cout << std::hex << std::setw(2) << std::setfill('0') << int(byte);
    std::cout << std::dec << "\n";
}

void intel_tests(bool live) {
    Intel invalid(0);
    CHECK(invalid.caps().status == Status::InvalidInput);
    CHECK(invalid.refine(chain(2, 1, 1)).x.size() == 2);
    CHECK(invalid.matrix_filter({}, 1).status == Status::InvalidInput);
    Intel gpu;
    auto& c = gpu.caps();
    CHECK(gpu.prices(UINT_MAX).empty() && gpu.congested(1).empty());
    CHECK(gpu.refine({}).status == Status::InvalidInput);
    std::array<Box, 2> boxes{{{10, 20, 30, 50}, {30, 51, 40, 55}}};
    auto filter = gpu.ray_filter(boxes, 1);
    CHECK(filter.pairs.size() == 1 && !filter.missed);
    if (c.status != Status::Ready) {
        CHECK(!live);
        std::cout << "Intel hardware unavailable, status " << int(c.status) << "\n";
        return;
    }
    std::cout << c.device << " coherent local " << c.coherent_local << " default " << c.default_width
              << " fp64 " << c.fp64 << "\n";
    CHECK(c.coherent_local);
    if (live) {
        CHECK(c.integrated && c.ballot16 && !c.fp64 && c.device.find("ADL-N") != std::string::npos);
        CHECK(c.ray == Status::CapabilityUnsupported && c.matrix == Status::CapabilityUnsupported);
        CHECK(filter.status == Status::CapabilityUnsupported);
        auto matrix = gpu.matrix_filter(boxes, 1, [](auto, bool, auto&) -> bool {
            throw std::runtime_error("unsupported matrix dispatch");
        });
        CHECK(matrix.status == Status::CapabilityUnsupported && matrix.pairs == filter.pairs &&
              !matrix.missed);
    }
    parity(gpu, c.ballot16);
    for (unsigned n : {1, 15, 16, 17, 63, 64, 65}) {
        auto view = gpu.prices(n);
        std::fill(view.begin(), view.end(), UINT_MAX);
        auto masks = gpu.congested(0);
        CHECK(masks.size() == (n + 15) / 16);
        CHECK(masks.back() == ((1u << ((n - 1) % 16 + 1)) - 1));
        CHECK(gpu.congested(UINT_MAX).back() == 0);
    }
    Intel portable(40000, false);
    CHECK(portable.caps().status == Status::Ready);
    parity(portable, false);
    CHECK(portable.refine(chain(5000, 2, 1)).status == Status::CapabilityUnsupported);
    for (auto fixture : {"thermal", "DC", "linear PEX SPICE"}) {
        auto s = fixture[0] == 't'   ? chain(129, 0.85, 0.21)
                 : fixture[0] == 'D' ? chain(73, 3.1, 1.4)
                                     : chain(33, 0.0017, 0.00051);
        auto result = gpu.refine(s);
        std::cout << fixture << " GPU corrections " << result.iterations << " residual " << result.error
                  << "\n";
        CHECK(result.status == Status::Ready && result.iterations >= 2 && result.error <= 1e-12);
        CHECK(s.relative(s.residual(result.x)) == result.error);
    }
    System ill{{0, 2, 4}, {0, 1, 0, 1}, {1, -1, -1, 1 + 0x1p-32}, {0, 0x1p-32}};
    auto refused = gpu.refine(ill, 3);
    CHECK(refused.iterations == 3 && refused.status == Status::Accuracy);
    CHECK((refused.x == std::vector<double>{1., 1.}) && refused.error == 0);
    std::cout << "Ill-conditioned solve refused after 3 corrections, CPU LU residual 0\n";
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::string_view(argv[1]) == "--faults") {
        faults(argv[2]);
        return 0;
    }
    check_system();
    clearance();
    cuda_tests(argc > 2 ? argv[2] : "");
    npu();
    intel_tests(argc > 1 && std::string_view(argv[1]) == "--live");
}
#endif
