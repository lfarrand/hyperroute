// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/fdtd_accel.hpp"

#include <memory>
#include <stdexcept>

namespace kr::detail {
struct FieldRefusal : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct FieldCoefficients {
    double scale;
    Difference u, v;
    bool operator==(const FieldCoefficients&) const = default;
};

struct FieldSpan {
    std::size_t start, length, coefficient, history;
};

#ifdef KR_FDTD_METAL
// The same allocation holds the six planes, CPML, transform, spans and table.
// Keep Objective-C objects in the Metal translation unit.
struct MetalFields {
    virtual ~MetalFields() = default;
    virtual double* contents() = 0;
    virtual void step() = 0;
    virtual void sum(std::size_t offset, std::size_t count) = 0;
};
std::unique_ptr<MetalFields> open_metal_fields(const FdtdOptions&, FdtdProfile&, std::size_t nodes,
                                             std::size_t bytes, std::size_t words,
                                             const std::array<std::vector<FieldSpan>, 4>&,
                                             std::span<const FieldCoefficients>);
#endif
}  // namespace kr::detail
