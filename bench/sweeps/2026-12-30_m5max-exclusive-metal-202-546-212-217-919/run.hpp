// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <chrono>
#include <fstream>
#include <iostream>
#include <iomanip>
#include <stdexcept>

using Timer = std::chrono::steady_clock;
inline double ms(Timer::time_point t) {
    return std::chrono::duration<double, std::milli>(Timer::now() - t).count();
}

inline void check(bool ok) {
    if (!ok) throw std::runtime_error("qualification failed");
}

inline std::ofstream out;
template<class V> void write_array(const V& v) {
    out.write(reinterpret_cast<const char*>(v.data()), v.size() * sizeof(*v.data()));
}

inline void start(const char* path) {
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(path, std::ios::binary);
    std::cout << std::setprecision(17);
}
