// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
// Build twice with Apple Clang. Define KR_APPLE_CPU_TRIAL only for arm.
#include "apple_vector.hpp"
#include "kr/apple_silicon_cpu_squeeze.hpp"

#include <chrono>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <pthread/qos.h>
#include <vector>

using kr::cq::Field;

namespace {
#ifdef KR_APPLE_CPU_TRIAL
constexpr auto kernel = kr::cq::Kernel::automatic;
#else
constexpr auto kernel = kr::cq::Kernel::scalar;
#endif

// Keep every output visible to the compiler. Read it after the timed loop.
void measure(const char* name, Field& output, int repeats, auto run) {
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < repeats; ++i) {
        run(i);
        asm volatile("" : : "r"(output.data()) : "memory");
    }
    const auto duration = std::chrono::steady_clock::now() - start;
    const double seconds = std::chrono::duration<double>(duration).count();
    std::cout << name << ' ' << seconds << ' ' << repeats << ' '
              << std::inner_product(output.begin(), output.end(), output.begin(), 0.0) << '\n';
}
}  // namespace

int main() {
    if (!kr::cq::set_wave_qos() || qos_class_self() != QOS_CLASS_USER_INTERACTIVE) return 1;
    std::cout << std::setprecision(17);
    constexpr unsigned n = 128, k = 256;
    Field d(n * n, 0.5), c(n * k), x(k * n), out;
    for (std::size_t i = 0; i < c.size(); ++i) {
        c[i] = std::sin(i * 0.017);
        x[i] = std::cos(i * 0.031);
    }
    measure("schur", out, 64, [&](int) { out = kr::cq::schur(n, k, d, c, x, kernel); });

    Field fine(262144, 0.125), error(fine.size() / 4);
    std::vector<unsigned long> indices(fine.size());
    for (std::size_t i = 0; i < error.size(); ++i) error[i] = std::sin(i * 0.015);
    for (std::size_t i = 0; i < fine.size(); ++i)
        indices[i] = (i / 1024) * 256 + (i % 512) / 2 + 1;
    measure("prolongate", fine, 1024, [&](int) { kr::detail::prolongate(fine, indices, error); });

    Field pins(4096);
    for (std::size_t i = 0; i < pins.size(); ++i) pins[i] = std::sin(i * 0.125);
    const double mean = std::accumulate(pins.begin(), pins.end(), 0.0) / pins.size();
    // Alternate the shift to keep the input range stable over many passes.
    measure("star", pins, 65536, [&](int i) {
        kr::detail::star_gradient(pins, i % 2 ? -mean : mean, 0.5, 2.0);
    });
}
