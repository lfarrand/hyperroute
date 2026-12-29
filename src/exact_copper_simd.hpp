// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Step MC6(a) (plan item 78): 64-byte-aligned single-slab Struct-of-Arrays (SoA) buckets and
// runtime-dispatched Scalar / AVX2 / AVX-512 exact-copper clearance kernels.
//
// Design invariants:
// - 100% pure integer math inside every SIMD kernel (zero floating-point instructions in SIMD
//   TUs). Every floating-point boundary fallback stays in router_negotiate.cpp unchanged, so
//   Scalar, AVX2, and AVX-512 return the exact same boolean conflict verdict on every input.
// - Single contiguous 64-byte-aligned slab per non-empty bucket:
//     * ExactDefBucket  (16 B header): cap = 8, 16, 32, ... -> 16 * cap B (2 cache lines at cap=8).
//     * ExactWideBucket (16 B header): cap = 8, 16, 32, ... -> 32 * cap B; hot filter prefix
//       (net, x, y, dx, dy, flags) lives in the first 16 * cap B so rejected buckets never touch
//       the cold qhw/qc cache lines.
//     * ExactViaBucket  (16 B header): cap = 1, 8, 16, 32, ... -> 48 * cap B; 1-via buckets stay
//       in a single 48 B allocation and run an inline scalar fast path.
// - Every SIMD load stays strictly within [0, cap_) of zero-initialized slab memory, so ASan,
//   UBSan, MSan, and page boundaries never observe out-of-bounds or uninitialized reads.
#pragma once

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <utility>

namespace kr::grid_router::exact_simd {

enum class SimdLevel : uint8_t {
    Scalar = 0,
    Avx2 = 1,
    Avx512 = 2,
    Neon = 3,
};

inline const char* simd_level_name(SimdLevel level) noexcept {
    switch (level) {
        case SimdLevel::Neon: return "neon";
        case SimdLevel::Avx512: return "avx512";
        case SimdLevel::Avx2: return "avx2";
        default: return "scalar";
    }
}

namespace detail {

inline uint8_t* alloc_slab64(std::size_t bytes) {
    auto* p = static_cast<uint8_t*>(::operator new(bytes, std::align_val_t{64}));
    std::memset(p, 0, bytes);
    return p;
}

inline void free_slab64(uint8_t* p) noexcept {
    if (p) ::operator delete(p, std::align_val_t{64});
}

}  // namespace detail

// Value views returned by bucket const_iterators (keeps self-checks and tests concise).
struct ExactDefTrackItem {
    int32_t net;
    int32_t x, y;
    int8_t dx, dy;
    uint8_t flags;
};

struct ExactWideTrackItem {
    int32_t net;
    int32_t x, y;
    int8_t dx, dy;
    uint8_t flags;
    double qhw;
    double qc;
};

struct ExactViaItem {
    int32_t net;
    int32_t x, y;
    int32_t l;
    double qvd_half;
    double qdrill;
    double qc;
    double qhw;
};

// ---------------------------------------------------------------------------
// ExactDefBucket: single-slab 64B-aligned SoA for default-class unit tracks.
// Layout for capacity C (C in {8, 16, 32, ...}):
//   [ 0*C,  4*C): int32_t net[C]
//   [ 4*C,  8*C): int32_t x[C]
//   [ 8*C, 12*C): int32_t y[C]
//   [12*C, 13*C): int8_t  dx[C]
//   [13*C, 14*C): int8_t  dy[C]
//   [14*C, 15*C): uint8_t flags[C]
//   [15*C, 16*C): padding (zeroed)
// ---------------------------------------------------------------------------
class ExactDefBucket {
public:
    ExactDefBucket() noexcept = default;
    ~ExactDefBucket() noexcept { detail::free_slab64(data_); }

    ExactDefBucket(const ExactDefBucket& o) {
        if (o.size_ == 0) return;
        const std::size_t bytes = static_cast<std::size_t>(o.cap_) * 16u;
        data_ = detail::alloc_slab64(bytes);
        std::memcpy(data_, o.data_, bytes);
        size_ = o.size_;
        cap_ = o.cap_;
    }

    ExactDefBucket& operator=(const ExactDefBucket& o) {
        if (this == &o) return *this;
        ExactDefBucket tmp(o);
        swap(tmp);
        return *this;
    }

    ExactDefBucket(ExactDefBucket&& o) noexcept : data_(o.data_), size_(o.size_), cap_(o.cap_) {
        o.data_ = nullptr;
        o.size_ = 0;
        o.cap_ = 0;
    }

    ExactDefBucket& operator=(ExactDefBucket&& o) noexcept {
        if (this == &o) return *this;
        detail::free_slab64(data_);
        data_ = o.data_;
        size_ = o.size_;
        cap_ = o.cap_;
        o.data_ = nullptr;
        o.size_ = 0;
        o.cap_ = 0;
        return *this;
    }

    void swap(ExactDefBucket& o) noexcept {
        std::swap(data_, o.data_);
        std::swap(size_, o.size_);
        std::swap(cap_, o.cap_);
    }

    bool empty() const noexcept { return size_ == 0; }
    uint32_t size() const noexcept { return size_; }
    uint32_t capacity() const noexcept { return cap_; }
    void clear() noexcept { size_ = 0; }

    const int32_t* net_data() const noexcept { return reinterpret_cast<const int32_t*>(data_); }
    const int32_t* x_data() const noexcept { return reinterpret_cast<const int32_t*>(data_ + static_cast<std::size_t>(cap_) * 4u); }
    const int32_t* y_data() const noexcept { return reinterpret_cast<const int32_t*>(data_ + static_cast<std::size_t>(cap_) * 8u); }
    const int8_t* dx_data() const noexcept { return reinterpret_cast<const int8_t*>(data_ + static_cast<std::size_t>(cap_) * 12u); }
    const int8_t* dy_data() const noexcept { return reinterpret_cast<const int8_t*>(data_ + static_cast<std::size_t>(cap_) * 13u); }
    const uint8_t* flags_data() const noexcept { return data_ + static_cast<std::size_t>(cap_) * 14u; }

    int32_t* net_data() noexcept { return reinterpret_cast<int32_t*>(data_); }
    int32_t* x_data() noexcept { return reinterpret_cast<int32_t*>(data_ + static_cast<std::size_t>(cap_) * 4u); }
    int32_t* y_data() noexcept { return reinterpret_cast<int32_t*>(data_ + static_cast<std::size_t>(cap_) * 8u); }
    int8_t* dx_data() noexcept { return reinterpret_cast<int8_t*>(data_ + static_cast<std::size_t>(cap_) * 12u); }
    int8_t* dy_data() noexcept { return reinterpret_cast<int8_t*>(data_ + static_cast<std::size_t>(cap_) * 13u); }
    uint8_t* flags_data() noexcept { return data_ + static_cast<std::size_t>(cap_) * 14u; }

    void push_back(int32_t net, int32_t x, int32_t y, int8_t dx, int8_t dy, uint8_t flags) {
        if (size_ == cap_) grow();
        const uint32_t i = size_++;
        net_data()[i] = net;
        x_data()[i] = x;
        y_data()[i] = y;
        dx_data()[i] = dx;
        dy_data()[i] = dy;
        flags_data()[i] = flags;
    }

    uint32_t erase_net(int32_t net) noexcept {
        if (size_ == 0) return 0;
        int32_t* nets = net_data();
        int32_t* xs = x_data();
        int32_t* ys = y_data();
        int8_t* dxs = dx_data();
        int8_t* dys = dy_data();
        uint8_t* fls = flags_data();
        uint32_t removed = 0;
        uint32_t i = 0;
        while (i < size_) {
            if (nets[i] == net) {
                const uint32_t last = --size_;
                if (i != last) {
                    nets[i] = nets[last];
                    xs[i] = xs[last];
                    ys[i] = ys[last];
                    dxs[i] = dxs[last];
                    dys[i] = dys[last];
                    fls[i] = fls[last];
                }
                ++removed;
            } else {
                ++i;
            }
        }
        return removed;
    }

    ExactDefTrackItem at(uint32_t i) const noexcept {
        return {net_data()[i], x_data()[i], y_data()[i], dx_data()[i], dy_data()[i], flags_data()[i]};
    }

    class const_iterator {
    public:
        const_iterator(const ExactDefBucket* b, uint32_t i) noexcept : b_(b), i_(i) {}
        ExactDefTrackItem operator*() const noexcept { return b_->at(i_); }
        const_iterator& operator++() noexcept {
            ++i_;
            return *this;
        }
        bool operator!=(const const_iterator& o) const noexcept { return i_ != o.i_; }
        bool operator==(const const_iterator& o) const noexcept { return i_ == o.i_; }

    private:
        const ExactDefBucket* b_;
        uint32_t i_;
    };

    const_iterator begin() const noexcept { return {this, 0}; }
    const_iterator end() const noexcept { return {this, size_}; }

private:
    void grow() {
        const uint32_t new_cap = (cap_ == 0) ? 8u : (cap_ * 2u);
        uint8_t* nd = detail::alloc_slab64(static_cast<std::size_t>(new_cap) * 16u);
        if (size_ > 0) {
            const std::size_t n = size_;
            std::memcpy(nd, net_data(), n * sizeof(int32_t));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 4u, x_data(), n * sizeof(int32_t));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 8u, y_data(), n * sizeof(int32_t));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 12u, dx_data(), n);
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 13u, dy_data(), n);
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 14u, flags_data(), n);
        }
        detail::free_slab64(data_);
        data_ = nd;
        cap_ = new_cap;
    }

    uint8_t* data_ = nullptr;
    uint32_t size_ = 0;
    uint32_t cap_ = 0;
};
static_assert(sizeof(ExactDefBucket) == 16, "ExactDefBucket stays smaller than std::vector");

// ---------------------------------------------------------------------------
// ExactWideBucket: single-slab 64B-aligned SoA for wide / high-clearance tracks.
// Layout for capacity C (C in {8, 16, 32, ...}):
//   [ 0*C, 16*C): identical hot prefix to ExactDefBucket (net, x, y, dx, dy, flags, pad)
//   [16*C, 24*C): double qhw[C]
//   [24*C, 32*C): double qc[C]
// ---------------------------------------------------------------------------
class ExactWideBucket {
public:
    ExactWideBucket() noexcept = default;
    ~ExactWideBucket() noexcept { detail::free_slab64(data_); }

    ExactWideBucket(const ExactWideBucket& o) {
        if (o.size_ == 0) return;
        const std::size_t bytes = static_cast<std::size_t>(o.cap_) * 32u;
        data_ = detail::alloc_slab64(bytes);
        std::memcpy(data_, o.data_, bytes);
        size_ = o.size_;
        cap_ = o.cap_;
    }

    ExactWideBucket& operator=(const ExactWideBucket& o) {
        if (this == &o) return *this;
        ExactWideBucket tmp(o);
        swap(tmp);
        return *this;
    }

    ExactWideBucket(ExactWideBucket&& o) noexcept : data_(o.data_), size_(o.size_), cap_(o.cap_) {
        o.data_ = nullptr;
        o.size_ = 0;
        o.cap_ = 0;
    }

    ExactWideBucket& operator=(ExactWideBucket&& o) noexcept {
        if (this == &o) return *this;
        detail::free_slab64(data_);
        data_ = o.data_;
        size_ = o.size_;
        cap_ = o.cap_;
        o.data_ = nullptr;
        o.size_ = 0;
        o.cap_ = 0;
        return *this;
    }

    void swap(ExactWideBucket& o) noexcept {
        std::swap(data_, o.data_);
        std::swap(size_, o.size_);
        std::swap(cap_, o.cap_);
    }

    bool empty() const noexcept { return size_ == 0; }
    uint32_t size() const noexcept { return size_; }
    uint32_t capacity() const noexcept { return cap_; }
    void clear() noexcept { size_ = 0; }

    const int32_t* net_data() const noexcept { return reinterpret_cast<const int32_t*>(data_); }
    const int32_t* x_data() const noexcept { return reinterpret_cast<const int32_t*>(data_ + static_cast<std::size_t>(cap_) * 4u); }
    const int32_t* y_data() const noexcept { return reinterpret_cast<const int32_t*>(data_ + static_cast<std::size_t>(cap_) * 8u); }
    const int8_t* dx_data() const noexcept { return reinterpret_cast<const int8_t*>(data_ + static_cast<std::size_t>(cap_) * 12u); }
    const int8_t* dy_data() const noexcept { return reinterpret_cast<const int8_t*>(data_ + static_cast<std::size_t>(cap_) * 13u); }
    const uint8_t* flags_data() const noexcept { return data_ + static_cast<std::size_t>(cap_) * 14u; }
    const double* qhw_data() const noexcept { return reinterpret_cast<const double*>(data_ + static_cast<std::size_t>(cap_) * 16u); }
    const double* qc_data() const noexcept { return reinterpret_cast<const double*>(data_ + static_cast<std::size_t>(cap_) * 24u); }

    int32_t* net_data() noexcept { return reinterpret_cast<int32_t*>(data_); }
    int32_t* x_data() noexcept { return reinterpret_cast<int32_t*>(data_ + static_cast<std::size_t>(cap_) * 4u); }
    int32_t* y_data() noexcept { return reinterpret_cast<int32_t*>(data_ + static_cast<std::size_t>(cap_) * 8u); }
    int8_t* dx_data() noexcept { return reinterpret_cast<int8_t*>(data_ + static_cast<std::size_t>(cap_) * 12u); }
    int8_t* dy_data() noexcept { return reinterpret_cast<int8_t*>(data_ + static_cast<std::size_t>(cap_) * 13u); }
    uint8_t* flags_data() noexcept { return data_ + static_cast<std::size_t>(cap_) * 14u; }
    double* qhw_data() noexcept { return reinterpret_cast<double*>(data_ + static_cast<std::size_t>(cap_) * 16u); }
    double* qc_data() noexcept { return reinterpret_cast<double*>(data_ + static_cast<std::size_t>(cap_) * 24u); }

    void push_back(int32_t net, int32_t x, int32_t y, int8_t dx, int8_t dy, uint8_t flags, double qhw, double qc) {
        if (size_ == cap_) grow();
        const uint32_t i = size_++;
        net_data()[i] = net;
        x_data()[i] = x;
        y_data()[i] = y;
        dx_data()[i] = dx;
        dy_data()[i] = dy;
        flags_data()[i] = flags;
        qhw_data()[i] = qhw;
        qc_data()[i] = qc;
    }

    uint32_t erase_net(int32_t net) noexcept {
        if (size_ == 0) return 0;
        int32_t* nets = net_data();
        int32_t* xs = x_data();
        int32_t* ys = y_data();
        int8_t* dxs = dx_data();
        int8_t* dys = dy_data();
        uint8_t* fls = flags_data();
        double* qhws = qhw_data();
        double* qcs = qc_data();
        uint32_t removed = 0;
        uint32_t i = 0;
        while (i < size_) {
            if (nets[i] == net) {
                const uint32_t last = --size_;
                if (i != last) {
                    nets[i] = nets[last];
                    xs[i] = xs[last];
                    ys[i] = ys[last];
                    dxs[i] = dxs[last];
                    dys[i] = dys[last];
                    fls[i] = fls[last];
                    qhws[i] = qhws[last];
                    qcs[i] = qcs[last];
                }
                ++removed;
            } else {
                ++i;
            }
        }
        return removed;
    }

    ExactWideTrackItem at(uint32_t i) const noexcept {
        return {net_data()[i], x_data()[i], y_data()[i], dx_data()[i], dy_data()[i],
                flags_data()[i], qhw_data()[i], qc_data()[i]};
    }

    class const_iterator {
    public:
        const_iterator(const ExactWideBucket* b, uint32_t i) noexcept : b_(b), i_(i) {}
        ExactWideTrackItem operator*() const noexcept { return b_->at(i_); }
        const_iterator& operator++() noexcept {
            ++i_;
            return *this;
        }
        bool operator!=(const const_iterator& o) const noexcept { return i_ != o.i_; }
        bool operator==(const const_iterator& o) const noexcept { return i_ == o.i_; }

    private:
        const ExactWideBucket* b_;
        uint32_t i_;
    };

    const_iterator begin() const noexcept { return {this, 0}; }
    const_iterator end() const noexcept { return {this, size_}; }

private:
    void grow() {
        const uint32_t new_cap = (cap_ == 0) ? 8u : (cap_ * 2u);
        uint8_t* nd = detail::alloc_slab64(static_cast<std::size_t>(new_cap) * 32u);
        if (size_ > 0) {
            const std::size_t n = size_;
            std::memcpy(nd, net_data(), n * sizeof(int32_t));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 4u, x_data(), n * sizeof(int32_t));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 8u, y_data(), n * sizeof(int32_t));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 12u, dx_data(), n);
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 13u, dy_data(), n);
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 14u, flags_data(), n);
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 16u, qhw_data(), n * sizeof(double));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 24u, qc_data(), n * sizeof(double));
        }
        detail::free_slab64(data_);
        data_ = nd;
        cap_ = new_cap;
    }

    uint8_t* data_ = nullptr;
    uint32_t size_ = 0;
    uint32_t cap_ = 0;
};
static_assert(sizeof(ExactWideBucket) == 16, "ExactWideBucket stays smaller than std::vector");

// ---------------------------------------------------------------------------
// ExactViaBucket: single-slab 64B-aligned SoA for through vias.
// Layout for capacity C (C in {1, 8, 16, 32, ...}):
//   [ 0*C,  4*C): int32_t net[C]
//   [ 4*C,  8*C): int32_t x[C]
//   [ 8*C, 12*C): int32_t y[C]
//   [12*C, 16*C): int32_t l[C]
//   [16*C, 24*C): double  qvd_half[C]
//   [24*C, 32*C): double  qdrill[C]
//   [32*C, 40*C): double  qc[C]
//   [40*C, 48*C): double  qhw[C]
// ---------------------------------------------------------------------------
class ExactViaBucket {
public:
    ExactViaBucket() noexcept = default;
    ~ExactViaBucket() noexcept { detail::free_slab64(data_); }

    ExactViaBucket(const ExactViaBucket& o) {
        if (o.size_ == 0) return;
        const std::size_t bytes = static_cast<std::size_t>(o.cap_) * 48u;
        data_ = detail::alloc_slab64(bytes);
        std::memcpy(data_, o.data_, bytes);
        size_ = o.size_;
        cap_ = o.cap_;
    }

    ExactViaBucket& operator=(const ExactViaBucket& o) {
        if (this == &o) return *this;
        ExactViaBucket tmp(o);
        swap(tmp);
        return *this;
    }

    ExactViaBucket(ExactViaBucket&& o) noexcept : data_(o.data_), size_(o.size_), cap_(o.cap_) {
        o.data_ = nullptr;
        o.size_ = 0;
        o.cap_ = 0;
    }

    ExactViaBucket& operator=(ExactViaBucket&& o) noexcept {
        if (this == &o) return *this;
        detail::free_slab64(data_);
        data_ = o.data_;
        size_ = o.size_;
        cap_ = o.cap_;
        o.data_ = nullptr;
        o.size_ = 0;
        o.cap_ = 0;
        return *this;
    }

    void swap(ExactViaBucket& o) noexcept {
        std::swap(data_, o.data_);
        std::swap(size_, o.size_);
        std::swap(cap_, o.cap_);
    }

    bool empty() const noexcept { return size_ == 0; }
    uint32_t size() const noexcept { return size_; }
    uint32_t capacity() const noexcept { return cap_; }
    void clear() noexcept { size_ = 0; }

    const int32_t* net_data() const noexcept { return reinterpret_cast<const int32_t*>(data_); }
    const int32_t* x_data() const noexcept { return reinterpret_cast<const int32_t*>(data_ + static_cast<std::size_t>(cap_) * 4u); }
    const int32_t* y_data() const noexcept { return reinterpret_cast<const int32_t*>(data_ + static_cast<std::size_t>(cap_) * 8u); }
    const int32_t* l_data() const noexcept { return reinterpret_cast<const int32_t*>(data_ + static_cast<std::size_t>(cap_) * 12u); }
    const double* qvd_half_data() const noexcept { return reinterpret_cast<const double*>(data_ + static_cast<std::size_t>(cap_) * 16u); }
    const double* qdrill_data() const noexcept { return reinterpret_cast<const double*>(data_ + static_cast<std::size_t>(cap_) * 24u); }
    const double* qc_data() const noexcept { return reinterpret_cast<const double*>(data_ + static_cast<std::size_t>(cap_) * 32u); }
    const double* qhw_data() const noexcept { return reinterpret_cast<const double*>(data_ + static_cast<std::size_t>(cap_) * 40u); }

    int32_t* net_data() noexcept { return reinterpret_cast<int32_t*>(data_); }
    int32_t* x_data() noexcept { return reinterpret_cast<int32_t*>(data_ + static_cast<std::size_t>(cap_) * 4u); }
    int32_t* y_data() noexcept { return reinterpret_cast<int32_t*>(data_ + static_cast<std::size_t>(cap_) * 8u); }
    int32_t* l_data() noexcept { return reinterpret_cast<int32_t*>(data_ + static_cast<std::size_t>(cap_) * 12u); }
    double* qvd_half_data() noexcept { return reinterpret_cast<double*>(data_ + static_cast<std::size_t>(cap_) * 16u); }
    double* qdrill_data() noexcept { return reinterpret_cast<double*>(data_ + static_cast<std::size_t>(cap_) * 24u); }
    double* qc_data() noexcept { return reinterpret_cast<double*>(data_ + static_cast<std::size_t>(cap_) * 32u); }
    double* qhw_data() noexcept { return reinterpret_cast<double*>(data_ + static_cast<std::size_t>(cap_) * 40u); }

    void push_back(int32_t net, int32_t x, int32_t y, int32_t l, double qvd_half, double qdrill, double qc, double qhw) {
        if (size_ == cap_) grow();
        const uint32_t i = size_++;
        net_data()[i] = net;
        x_data()[i] = x;
        y_data()[i] = y;
        l_data()[i] = l;
        qvd_half_data()[i] = qvd_half;
        qdrill_data()[i] = qdrill;
        qc_data()[i] = qc;
        qhw_data()[i] = qhw;
    }

    uint32_t erase_net(int32_t net) noexcept {
        if (size_ == 0) return 0;
        int32_t* nets = net_data();
        int32_t* xs = x_data();
        int32_t* ys = y_data();
        int32_t* ls = l_data();
        double* qvds = qvd_half_data();
        double* qdrs = qdrill_data();
        double* qcs = qc_data();
        double* qhws = qhw_data();
        uint32_t removed = 0;
        uint32_t i = 0;
        while (i < size_) {
            if (nets[i] == net) {
                const uint32_t last = --size_;
                if (i != last) {
                    nets[i] = nets[last];
                    xs[i] = xs[last];
                    ys[i] = ys[last];
                    ls[i] = ls[last];
                    qvds[i] = qvds[last];
                    qdrs[i] = qdrs[last];
                    qcs[i] = qcs[last];
                    qhws[i] = qhws[last];
                }
                ++removed;
            } else {
                ++i;
            }
        }
        return removed;
    }

    ExactViaItem at(uint32_t i) const noexcept {
        return {net_data()[i], x_data()[i], y_data()[i], l_data()[i],
                qvd_half_data()[i], qdrill_data()[i], qc_data()[i], qhw_data()[i]};
    }

    class const_iterator {
    public:
        const_iterator(const ExactViaBucket* b, uint32_t i) noexcept : b_(b), i_(i) {}
        ExactViaItem operator*() const noexcept { return b_->at(i_); }
        const_iterator& operator++() noexcept {
            ++i_;
            return *this;
        }
        bool operator!=(const const_iterator& o) const noexcept { return i_ != o.i_; }
        bool operator==(const const_iterator& o) const noexcept { return i_ == o.i_; }

    private:
        const ExactViaBucket* b_;
        uint32_t i_;
    };

    const_iterator begin() const noexcept { return {this, 0}; }
    const_iterator end() const noexcept { return {this, size_}; }

private:
    void grow() {
        const uint32_t new_cap = (cap_ == 0) ? 1u : (cap_ == 1u ? 8u : cap_ * 2u);
        uint8_t* nd = detail::alloc_slab64(static_cast<std::size_t>(new_cap) * 48u);
        if (size_ > 0) {
            const std::size_t n = size_;
            std::memcpy(nd, net_data(), n * sizeof(int32_t));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 4u, x_data(), n * sizeof(int32_t));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 8u, y_data(), n * sizeof(int32_t));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 12u, l_data(), n * sizeof(int32_t));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 16u, qvd_half_data(), n * sizeof(double));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 24u, qdrill_data(), n * sizeof(double));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 32u, qc_data(), n * sizeof(double));
            std::memcpy(nd + static_cast<std::size_t>(new_cap) * 40u, qhw_data(), n * sizeof(double));
        }
        detail::free_slab64(data_);
        data_ = nd;
        cap_ = new_cap;
    }

    uint8_t* data_ = nullptr;
    uint32_t size_ = 0;
    uint32_t cap_ = 0;
};
static_assert(sizeof(ExactViaBucket) == 16, "ExactViaBucket stays smaller than std::vector");

// ---------------------------------------------------------------------------
// Shared pure-integer geometry helpers (used by Scalar, AVX2, AVX-512, and router_negotiate.cpp).
// ---------------------------------------------------------------------------
inline int32_t isqrt_floor(int64_t v) noexcept {
    if (v <= 0) return 0;
    int64_t r = static_cast<int64_t>(std::sqrt(static_cast<double>(v)));
    while (r < 3037000499LL && (r + 1) * (r + 1) <= v) ++r;
    while (r > 0 && r * r > v) --r;
    return static_cast<int32_t>(r);
}

// Exact integer 2 * dist_point_segment((0, 0), (rx, ry), (rx + dx, ry + dy))^2 for dx, dy in {-1, 0, 1}.
inline int64_t unit_pt_seg_d2_twice(int64_t rx, int64_t ry, int64_t dx, int64_t dy) noexcept {
    const int64_t len2 = dx * dx + dy * dy;  // 0, 1, or 2
    const int64_t r2 = rx * rx + ry * ry;
    if (len2 == 0) return 2 * r2;
    const int64_t num = -(rx * dx + ry * dy);
    if (num <= 0) return 2 * r2;
    if (num >= len2) return 2 * (r2 - 2 * num + len2);
    // Only reachable when len2 == 2 and num == 1 (t = 0.5).
    return 2 * r2 - 1;
}

// Exact integer 2 * dist_segment_segment((0, 0)->(sdx, sdy), (ax, ay)->(ax + dx, ay + dy))^2
// when the two unit-step segments have disjoint AABBs (so segments_intersect is guaranteed false).
inline int64_t unit_seg_seg_d2_twice(int64_t sdx, int64_t sdy, int64_t ax, int64_t ay, int64_t dx, int64_t dy) noexcept {
    if (dx == 0 && dy == 0) return unit_pt_seg_d2_twice(-ax, -ay, sdx, sdy);
    int64_t d2 = unit_pt_seg_d2_twice(ax, ay, dx, dy);
    d2 = std::min(d2, unit_pt_seg_d2_twice(ax - sdx, ay - sdy, dx, dy));
    d2 = std::min(d2, unit_pt_seg_d2_twice(-ax, -ay, sdx, sdy));
    d2 = std::min(d2, unit_pt_seg_d2_twice(-(ax + dx), -(ay + dy), sdx, sdy));
    return d2;
}

template <class F>
inline bool for_each_2d_bucket(const uint64_t* bits_base, int bx0, int bx1, int by0, int by1, int exact_bw,
                               int exact_bx, F&& fn) {
    if (bx0 > bx1 || by0 > by1) return false;
    const int w0 = bx0 >> 6, w1 = bx1 >> 6;
    const uint64_t m0 = ~uint64_t{0} << (bx0 & 63);
    const uint64_t m1 = ~uint64_t{0} >> (63 - (bx1 & 63));
    for (int by = by0; by <= by1; ++by) {
        const uint64_t* wrow = bits_base + static_cast<std::size_t>(by) * static_cast<std::size_t>(exact_bw);
        const std::size_t brow = static_cast<std::size_t>(by) * static_cast<std::size_t>(exact_bx);
        for (int w = w0; w <= w1; ++w) {
            uint64_t bits = wrow[w];
            if (w == w0) bits &= m0;
            if (w == w1) bits &= m1;
            while (bits) {
                const int bit = std::countr_zero(bits);
                bits &= bits - 1;
                const int bx = (w << 6) + bit;
                if (fn(brow + static_cast<std::size_t>(bx))) return true;
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// Query descriptors & callbacks for runtime-dispatched kernels.
// ---------------------------------------------------------------------------
static constexpr int32_t kFast32MaxRadius = 20000;
static constexpr int64_t kFast32MaxBoxD2 = 400'000'000LL;
static constexpr int64_t kFast32MaxD2Twice = 800'100'000LL;

struct DefVertexQuery {
    int32_t match_net = -1;
    bool single_other = false;
    const int32_t* ov_slot = nullptr;
    int32_t x = 0, y = 0;
    bool fast = false;
    bool fast32 = false;
    int32_t xlo = 0, xhi = 0, ylo = 0, yhi = 0;
    int32_t hi_box_d2_32 = 0, lo_pt_d2_32 = 0, hi_d2_twice_32 = 0, lo_d2_twice_32 = 0;
    int64_t hi_box_d2 = 0, lo_pt_d2 = 0, hi_d2_twice = 0, lo_d2_twice = 0;
};

struct DefSegmentQuery {
    int32_t match_net = -1;
    bool single_other = false;
    const int32_t* ov_slot = nullptr;
    int32_t x0 = 0, y0 = 0;
    int32_t sdx = 0, sdy = 0;
    int32_t qx0 = 0, qx1 = 0, qy0 = 0, qy1 = 0;
    bool fast = false;
    bool fast32 = false;
    int32_t xlo = 0, xhi = 0, ylo = 0, yhi = 0;
    int32_t hi_box_d2_32 = 0, lo_pt_d2_32 = 0, hi_d2_twice_32 = 0, lo_d2_twice_32 = 0;
    int64_t hi_box_d2 = 0, lo_pt_d2 = 0, hi_d2_twice = 0, lo_d2_twice = 0;
};

struct TrackBoxQuery {
    int32_t match_net = -1;
    bool single_other = false;
    const int32_t* ov_slot = nullptr;
    int32_t x0 = 0, y0 = 0;
    int32_t qx0 = 0, qx1 = 0, qy0 = 0, qy1 = 0;
    bool fast = false;
    bool fast32 = false;
    int32_t xlo = 0, xhi = 0, ylo = 0, yhi = 0;
    int32_t hi_box_d2_32 = 0;
    int64_t hi_box_d2 = 0;
};

struct ViaBoxQuery {
    int32_t match_net = -1;
    bool single_other = false;
    const int32_t* ov_slot = nullptr;
    int32_t x0 = 0, y0 = 0;
    int32_t qx0 = 0, qx1 = 0, qy0 = 0, qy1 = 0;
    bool fast = false;
    bool fast32 = false;
    int32_t xlo = 0, xhi = 0, ylo = 0, yhi = 0;
    int32_t hi_box_d2_32 = 0;
    int64_t hi_box_d2 = 0;
};

inline bool coords_in_i32_guard(int64_t lo, int64_t hi) noexcept {
    constexpr int64_t kMin = static_cast<int64_t>(std::numeric_limits<int32_t>::min()) + 4;
    constexpr int64_t kMax = static_cast<int64_t>(std::numeric_limits<int32_t>::max()) - 4;
    return lo >= kMin && hi <= kMax;
}

inline DefVertexQuery make_def_vertex_query(int32_t match_net, bool single_other, const int32_t* ov_slot,
                                            int32_t x, int32_t y, bool fast, int64_t hi_box_d2, int64_t lo_pt_d2,
                                            int64_t hi_d2_twice, int64_t lo_d2_twice) noexcept {
    DefVertexQuery q;
    q.match_net = match_net;
    q.single_other = single_other;
    q.ov_slot = ov_slot;
    q.x = x;
    q.y = y;
    q.fast = fast;
    q.hi_box_d2 = hi_box_d2;
    q.lo_pt_d2 = lo_pt_d2;
    q.hi_d2_twice = hi_d2_twice;
    q.lo_d2_twice = lo_d2_twice;
    if (fast && hi_box_d2 >= 0 && hi_box_d2 <= kFast32MaxBoxD2 && lo_pt_d2 >= 0 && lo_pt_d2 <= kFast32MaxBoxD2 + 1 &&
        hi_d2_twice >= 0 && hi_d2_twice <= kFast32MaxD2Twice && lo_d2_twice >= 0 && lo_d2_twice <= kFast32MaxD2Twice) {
        const int32_t r = isqrt_floor(hi_box_d2);
        const int64_t xlo64 = static_cast<int64_t>(x) - r - 1;
        const int64_t xhi64 = static_cast<int64_t>(x) + r + 1;
        const int64_t ylo64 = static_cast<int64_t>(y) - r - 1;
        const int64_t yhi64 = static_cast<int64_t>(y) + r + 1;
        if (r <= kFast32MaxRadius && coords_in_i32_guard(xlo64, xhi64) && coords_in_i32_guard(ylo64, yhi64)) {
            q.fast32 = true;
            q.xlo = static_cast<int32_t>(xlo64);
            q.xhi = static_cast<int32_t>(xhi64);
            q.ylo = static_cast<int32_t>(ylo64);
            q.yhi = static_cast<int32_t>(yhi64);
            q.hi_box_d2_32 = static_cast<int32_t>(hi_box_d2);
            q.lo_pt_d2_32 = static_cast<int32_t>(lo_pt_d2);
            q.hi_d2_twice_32 = static_cast<int32_t>(hi_d2_twice);
            q.lo_d2_twice_32 = static_cast<int32_t>(lo_d2_twice);
        }
    }
    return q;
}

inline DefSegmentQuery make_def_segment_query(int32_t match_net, bool single_other, const int32_t* ov_slot,
                                              int32_t x0, int32_t y0, int32_t sdx, int32_t sdy, bool fast,
                                              int64_t hi_box_d2, int64_t lo_pt_d2, int64_t hi_d2_twice,
                                              int64_t lo_d2_twice) noexcept {
    DefSegmentQuery q;
    q.match_net = match_net;
    q.single_other = single_other;
    q.ov_slot = ov_slot;
    q.x0 = x0;
    q.y0 = y0;
    q.sdx = sdx;
    q.sdy = sdy;
    q.qx0 = sdx < 0 ? sdx : 0;
    q.qx1 = sdx > 0 ? sdx : 0;
    q.qy0 = sdy < 0 ? sdy : 0;
    q.qy1 = sdy > 0 ? sdy : 0;
    q.fast = fast;
    q.hi_box_d2 = hi_box_d2;
    q.lo_pt_d2 = lo_pt_d2;
    q.hi_d2_twice = hi_d2_twice;
    q.lo_d2_twice = lo_d2_twice;
    if (fast && hi_box_d2 >= 0 && hi_box_d2 <= kFast32MaxBoxD2 && lo_pt_d2 >= 0 && lo_pt_d2 <= kFast32MaxBoxD2 + 1 &&
        hi_d2_twice >= 0 && hi_d2_twice <= kFast32MaxD2Twice && lo_d2_twice >= 0 && lo_d2_twice <= kFast32MaxD2Twice &&
        sdx >= -1 && sdx <= 1 && sdy >= -1 && sdy <= 1) {
        const int32_t r = isqrt_floor(hi_box_d2);
        const int64_t xlo64 = static_cast<int64_t>(x0) + q.qx0 - r - 1;
        const int64_t xhi64 = static_cast<int64_t>(x0) + q.qx1 + r + 1;
        const int64_t ylo64 = static_cast<int64_t>(y0) + q.qy0 - r - 1;
        const int64_t yhi64 = static_cast<int64_t>(y0) + q.qy1 + r + 1;
        if (r <= kFast32MaxRadius && coords_in_i32_guard(xlo64, xhi64) && coords_in_i32_guard(ylo64, yhi64)) {
            q.fast32 = true;
            q.xlo = static_cast<int32_t>(xlo64);
            q.xhi = static_cast<int32_t>(xhi64);
            q.ylo = static_cast<int32_t>(ylo64);
            q.yhi = static_cast<int32_t>(yhi64);
            q.hi_box_d2_32 = static_cast<int32_t>(hi_box_d2);
            q.lo_pt_d2_32 = static_cast<int32_t>(lo_pt_d2);
            q.hi_d2_twice_32 = static_cast<int32_t>(hi_d2_twice);
            q.lo_d2_twice_32 = static_cast<int32_t>(lo_d2_twice);
        }
    }
    return q;
}

inline TrackBoxQuery make_track_box_query(int32_t match_net, bool single_other, const int32_t* ov_slot,
                                          int32_t x0, int32_t y0, int32_t qx0, int32_t qx1, int32_t qy0, int32_t qy1,
                                          bool fast, int64_t hi_box_d2) noexcept {
    TrackBoxQuery q;
    q.match_net = match_net;
    q.single_other = single_other;
    q.ov_slot = ov_slot;
    q.x0 = x0;
    q.y0 = y0;
    q.qx0 = qx0;
    q.qx1 = qx1;
    q.qy0 = qy0;
    q.qy1 = qy1;
    q.fast = fast;
    q.hi_box_d2 = hi_box_d2;
    if (fast && hi_box_d2 >= 0 && hi_box_d2 <= kFast32MaxBoxD2 && qx0 >= -1 && qx1 <= 1 && qy0 >= -1 && qy1 <= 1) {
        const int32_t r = isqrt_floor(hi_box_d2);
        const int64_t xlo64 = static_cast<int64_t>(x0) + qx0 - r - 1;
        const int64_t xhi64 = static_cast<int64_t>(x0) + qx1 + r + 1;
        const int64_t ylo64 = static_cast<int64_t>(y0) + qy0 - r - 1;
        const int64_t yhi64 = static_cast<int64_t>(y0) + qy1 + r + 1;
        if (r <= kFast32MaxRadius && coords_in_i32_guard(xlo64, xhi64) && coords_in_i32_guard(ylo64, yhi64)) {
            q.fast32 = true;
            q.xlo = static_cast<int32_t>(xlo64);
            q.xhi = static_cast<int32_t>(xhi64);
            q.ylo = static_cast<int32_t>(ylo64);
            q.yhi = static_cast<int32_t>(yhi64);
            q.hi_box_d2_32 = static_cast<int32_t>(hi_box_d2);
        }
    }
    return q;
}

inline ViaBoxQuery make_via_box_query(int32_t match_net, bool single_other, const int32_t* ov_slot,
                                      int32_t x0, int32_t y0, int32_t qx0, int32_t qx1, int32_t qy0, int32_t qy1,
                                      bool fast, int64_t hi_box_d2) noexcept {
    ViaBoxQuery q;
    q.match_net = match_net;
    q.single_other = single_other;
    q.ov_slot = ov_slot;
    q.x0 = x0;
    q.y0 = y0;
    q.qx0 = qx0;
    q.qx1 = qx1;
    q.qy0 = qy0;
    q.qy1 = qy1;
    q.fast = fast;
    q.hi_box_d2 = hi_box_d2;
    if (fast && hi_box_d2 >= 0 && hi_box_d2 <= kFast32MaxBoxD2 && qx0 >= -1 && qx1 <= 1 && qy0 >= -1 && qy1 <= 1) {
        const int32_t r = isqrt_floor(hi_box_d2);
        const int64_t xlo64 = static_cast<int64_t>(x0) + qx0 - r;
        const int64_t xhi64 = static_cast<int64_t>(x0) + qx1 + r;
        const int64_t ylo64 = static_cast<int64_t>(y0) + qy0 - r;
        const int64_t yhi64 = static_cast<int64_t>(y0) + qy1 + r;
        if (r <= kFast32MaxRadius && coords_in_i32_guard(xlo64, xhi64) && coords_in_i32_guard(ylo64, yhi64)) {
            q.fast32 = true;
            q.xlo = static_cast<int32_t>(xlo64);
            q.xhi = static_cast<int32_t>(xhi64);
            q.ylo = static_cast<int32_t>(ylo64);
            q.yhi = static_cast<int32_t>(yhi64);
            q.hi_box_d2_32 = static_cast<int32_t>(hi_box_d2);
        }
    }
    return q;
}

using DefFallbackFn = bool (*)(void* ctx, std::size_t bucket_idx, uint32_t item_idx);
using BoxHitFn = bool (*)(void* ctx, std::size_t bucket_idx, uint32_t item_idx, int64_t box_d2);

struct ExactCopperOps {
    SimdLevel level = SimdLevel::Scalar;

    bool (*scan_def_vertex_grid)(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                                 const ExactDefBucket* buckets, const DefVertexQuery& q, DefFallbackFn fallback,
                                 void* cb_ctx) = nullptr;

    bool (*scan_def_segment_grid)(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                                  const ExactDefBucket* buckets, const DefSegmentQuery& q, DefFallbackFn fallback,
                                  void* cb_ctx) = nullptr;

    bool (*scan_wide_grid)(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                           const ExactWideBucket* buckets, const TrackBoxQuery& q, BoxHitFn on_hit,
                           void* cb_ctx) = nullptr;

    bool (*scan_via_grid)(const uint64_t* bits, int bx0, int bx1, int by0, int by1, int exact_bw, int exact_bx,
                          const ExactViaBucket* buckets, const ViaBoxQuery& q, BoxHitFn on_hit,
                          void* cb_ctx) = nullptr;

    // Single-bucket entry points (for unit testing & micro-benchmarks).
    bool (*scan_def_vertex_bucket)(const ExactDefBucket& b, const DefVertexQuery& q, DefFallbackFn fallback,
                                   void* cb_ctx) = nullptr;
    bool (*scan_def_segment_bucket)(const ExactDefBucket& b, const DefSegmentQuery& q, DefFallbackFn fallback,
                                    void* cb_ctx) = nullptr;
    bool (*scan_wide_bucket)(const ExactWideBucket& b, const TrackBoxQuery& q, BoxHitFn on_hit,
                             void* cb_ctx) = nullptr;
    bool (*scan_via_bucket)(const ExactViaBucket& b, const ViaBoxQuery& q, BoxHitFn on_hit,
                            void* cb_ctx) = nullptr;
};

// Best enabled backend on this CPU (cached once per process).
SimdLevel detected_simd_level() noexcept;

// Active dispatch table (defaults to detected_simd_level()).
const ExactCopperOps& exact_copper_ops() noexcept;

// Specific backend table, or nullptr if unsupported on the current CPU/architecture.
const ExactCopperOps* exact_copper_ops_for(SimdLevel level) noexcept;

// Test-only scoped override of the active backend (returns false if level is unsupported).
class ScopedSimdOverride {
public:
    explicit ScopedSimdOverride(SimdLevel level) noexcept;
    ~ScopedSimdOverride() noexcept;
    ScopedSimdOverride(const ScopedSimdOverride&) = delete;
    ScopedSimdOverride& operator=(const ScopedSimdOverride&) = delete;
    bool active() const noexcept { return applied_; }

private:
    const ExactCopperOps* prev_ = nullptr;
    bool applied_ = false;
};

// Internal backend tables defined in their respective translation units.
const ExactCopperOps& exact_copper_ops_scalar() noexcept;
#if defined(KR_EXACT_SIMD_X86_64)
const ExactCopperOps& exact_copper_ops_avx2() noexcept;
const ExactCopperOps& exact_copper_ops_avx512() noexcept;
#endif

}  // namespace kr::grid_router::exact_simd
