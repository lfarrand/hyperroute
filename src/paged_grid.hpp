// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Two-level 32x32 spatial tile-paged per-worker A* scratch containers (plan item 75, Step MC3).
//
// Each worker owns a lightweight pointer directory over 32x32 spatial tiles (1024 cells/tile)
// backed by a slab arena that never invalidates tile pointers on growth:
//   - Untouched tiles stay null; read-only lookups return a static default-constructed T{}
//     without allocating a tile.
//   - Writes lazily materialize a tile from the worker's slab arena, value-initialized to T{}.
//   - Inside A*, an interior cell ((x & 31) in [1..30], (y & 31) in [1..30] -- 87.9% of cells)
//     shares its tile pointer with all 8 planar neighbors, avoiding any directory lookup and
//     keeping vertical/diagonal neighbors 512 bytes apart instead of one full board row apart.
//   - Between independent nets (when all live flags are cleared), recycle() clears active
//     directory entries in O(active_tiles) and reuses retained warm slabs without OS page faults,
//     freeing temporary overflow slabs above the retained working-set cap.
#pragma once

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

#include "astar_heap.hpp"
#include "page_alloc.hpp"

namespace kr::detail {

inline constexpr int kTileShift = 5;
inline constexpr int kTileSize = 1 << kTileShift;                             // 32
inline constexpr int kTileMask = kTileSize - 1;                               // 31
inline constexpr std::size_t kTileCells = static_cast<std::size_t>(kTileSize) * kTileSize;  // 1024

// Planar 8-neighbor offsets inside a 32x32 tile (matching kDx / kDy order in router_internal.hpp:
// {+1,0}, {+1,+1}, {0,+1}, {-1,+1}, {-1,0}, {-1,-1}, {0,-1}, {+1,-1}).
inline constexpr int kTileStep[8] = {
    1, kTileSize + 1, kTileSize, kTileSize - 1,
    -1, -kTileSize - 1, -kTileSize, -kTileSize + 1
};

#if defined(_MSC_VER) && !defined(__clang__)
#define KR_NOINLINE __declspec(noinline)
#else
#define KR_NOINLINE __attribute__((noinline))
#endif

// Slab arena backing 32x32 tiles of T. Slabs are independent allocations so tile pointers stay
// stable across growth. When a PagePool is active (--large-pages), slabs are sized to the large
// page granularity (when the grid is large enough) and tracked through the pool; otherwise slabs
// grow geometrically from 4 tiles up to 64 tiles via operator new.
template <class T>
class PagedTilePool {
    static_assert(std::is_trivially_destructible_v<T>, "PagedTilePool requires trivially destructible T");
    static_assert(alignof(T) <= __STDCPP_DEFAULT_NEW_ALIGNMENT__,
                  "PagedTilePool assumes default new alignment satisfies alignof(T)");

public:
    static constexpr std::size_t kTileBytes = kTileCells * sizeof(T);
    static constexpr std::size_t kMinOrdinarySlabTiles = 4;
    static constexpr std::size_t kMaxOrdinarySlabTiles = 64;

    PagedTilePool() = default;
    PagedTilePool(const PagedTilePool&) = delete;
    PagedTilePool& operator=(const PagedTilePool&) = delete;

    PagedTilePool(PagedTilePool&& o) noexcept
        : pool_(o.pool_),
          name_(o.name_),
          slabs_(std::move(o.slabs_)),
          cur_slab_(o.cur_slab_),
          cur_tile_(o.cur_tile_),
          allocated_tiles_(o.allocated_tiles_),
          peak_tiles_(o.peak_tiles_),
          total_slab_tiles_(o.total_slab_tiles_),
          total_tiles_(o.total_tiles_),
          recycle_count_(o.recycle_count_) {
        o.slabs_.clear();
        o.cur_slab_ = 0;
        o.cur_tile_ = 0;
        o.allocated_tiles_ = 0;
        o.peak_tiles_ = 0;
        o.total_slab_tiles_ = 0;
        o.total_tiles_ = 0;
        o.recycle_count_ = 0;
    }

    PagedTilePool& operator=(PagedTilePool&& o) noexcept {
        if (this != &o) {
            release_all();
            pool_ = o.pool_;
            name_ = o.name_;
            slabs_ = std::move(o.slabs_);
            cur_slab_ = o.cur_slab_;
            cur_tile_ = o.cur_tile_;
            allocated_tiles_ = o.allocated_tiles_;
            peak_tiles_ = o.peak_tiles_;
            total_slab_tiles_ = o.total_slab_tiles_;
            total_tiles_ = o.total_tiles_;
            recycle_count_ = o.recycle_count_;
            o.slabs_.clear();
            o.cur_slab_ = 0;
            o.cur_tile_ = 0;
            o.allocated_tiles_ = 0;
            o.peak_tiles_ = 0;
            o.total_slab_tiles_ = 0;
            o.total_tiles_ = 0;
            o.recycle_count_ = 0;
        }
        return *this;
    }

    ~PagedTilePool() { release_all(); }

    void reset(std::size_t total_tiles, PagePool* pool, const char* name) {
        release_all();
        pool_ = pool;
        name_ = name ? name : "";
        total_tiles_ = total_tiles;
        allocated_tiles_ = 0;
        peak_tiles_ = 0;
        recycle_count_ = 0;
    }

    void release_all() noexcept {
        for (const Slab& s : slabs_) {
            const std::size_t bytes = s.tiles * kTileBytes;
            if (s.pooled && pool_) pool_->deallocate(s.data, bytes);
            else ::operator delete(s.data);
        }
        slabs_.clear();
        cur_slab_ = 0;
        cur_tile_ = 0;
        allocated_tiles_ = 0;
        total_slab_tiles_ = 0;
    }

    T* acquire_tile() {
        T* p = nullptr;
        if (cur_slab_ < slabs_.size() && cur_tile_ < slabs_[cur_slab_].tiles) {
            p = slabs_[cur_slab_].data + cur_tile_ * kTileCells;
            ++cur_tile_;
        } else {
            p = acquire_tile_slow();
        }
        std::fill_n(p, kTileCells, T{});
        ++allocated_tiles_;
        if (allocated_tiles_ > peak_tiles_) peak_tiles_ = allocated_tiles_;
        return p;
    }

    // Rewind the slab bump cursor and release any temporary overflow slabs above `retain_bytes`
    // (always keeping at least one slab if any was allocated).
    void recycle(std::size_t retain_bytes) noexcept {
        allocated_tiles_ = 0;
        cur_slab_ = 0;
        cur_tile_ = 0;
        ++recycle_count_;
        while (slabs_.size() > 1 && total_slab_tiles_ * kTileBytes > retain_bytes) {
            const Slab s = slabs_.back();
            slabs_.pop_back();
            total_slab_tiles_ -= s.tiles;
            const std::size_t bytes = s.tiles * kTileBytes;
            if (s.pooled && pool_) pool_->deallocate(s.data, bytes);
            else ::operator delete(s.data);
        }
    }

    std::size_t allocated_tiles() const noexcept { return allocated_tiles_; }
    std::size_t peak_tiles() const noexcept { return peak_tiles_; }
    std::size_t total_tiles() const noexcept { return total_tiles_; }
    std::size_t allocated_bytes() const noexcept { return allocated_tiles_ * kTileBytes; }
    std::size_t slab_bytes() const noexcept { return total_slab_tiles_ * kTileBytes; }
    std::size_t slab_count() const noexcept { return slabs_.size(); }
    std::size_t recycle_count() const noexcept { return recycle_count_; }

private:
    struct Slab {
        T* data = nullptr;
        std::size_t tiles = 0;
        bool pooled = false;
    };

    KR_NOINLINE T* acquire_tile_slow() {
        if (cur_slab_ < slabs_.size() && cur_tile_ >= slabs_[cur_slab_].tiles) {
            ++cur_slab_;
            cur_tile_ = 0;
        }
        if (cur_slab_ < slabs_.size()) {
            T* p = slabs_[cur_slab_].data;
            cur_tile_ = 1;
            return p;
        }
        allocate_slab();
        cur_slab_ = slabs_.size() - 1;
        cur_tile_ = 1;
        return slabs_[cur_slab_].data;
    }

    void allocate_slab() {
        const bool use_pool = pool_ && pool_->on();
        std::size_t want = 0;
        if (use_pool) {
            std::size_t page = PagePool::system_page_bytes();
            if (page == 0) page = 2u * 1024u * 1024u;
            const std::size_t large_tiles = std::max<std::size_t>(1, page / kTileBytes);
            if (total_tiles_ >= large_tiles) {
                want = large_tiles;
            } else {
                want = std::max<std::size_t>(1, total_tiles_);
            }
        } else {
            if (slabs_.empty()) {
                want = kMinOrdinarySlabTiles;
            } else {
                want = std::min(kMaxOrdinarySlabTiles, slabs_.back().tiles * 2);
            }
            if (total_tiles_ > total_slab_tiles_) {
                const std::size_t rem = total_tiles_ - total_slab_tiles_;
                want = std::min(want, std::max<std::size_t>(1, rem));
            }
        }
        const std::size_t bytes = want * kTileBytes;
        void* raw = use_pool ? pool_->allocate(name_, bytes) : ::operator new(bytes);
        slabs_.push_back(Slab{static_cast<T*>(raw), want, use_pool});
        total_slab_tiles_ += want;
    }

    PagePool* pool_ = nullptr;
    const char* name_ = "";
    std::vector<Slab> slabs_;
    std::size_t cur_slab_ = 0;
    std::size_t cur_tile_ = 0;
    std::size_t allocated_tiles_ = 0;
    std::size_t peak_tiles_ = 0;
    std::size_t total_slab_tiles_ = 0;
    std::size_t total_tiles_ = 0;
    std::size_t recycle_count_ = 0;
};

// -----------------------------------------------------------------------------
// Two-level 32x32 tile-paged 2D grid (per (x, y), e.g., SiteRec).
// -----------------------------------------------------------------------------
template <class T>
class PagedGrid2D {
public:
    PagedGrid2D() = default;
    PagedGrid2D(const PagedGrid2D&) = delete;
    PagedGrid2D& operator=(const PagedGrid2D&) = delete;
    PagedGrid2D(PagedGrid2D&&) noexcept = default;
    PagedGrid2D& operator=(PagedGrid2D&&) noexcept = default;
    ~PagedGrid2D() = default;

    void init(int nx, int ny, PagePool* pool = nullptr, const char* name = "") {
        nx_ = nx;
        ny_ = ny;
        tx_ = nx > 0 ? ((nx + kTileMask) >> kTileShift) : 0;
        ty_ = ny > 0 ? ((ny + kTileMask) >> kTileShift) : 0;
        div_x_ = FastDiv(static_cast<uint32_t>(std::max(1, nx)));
        const std::size_t total = static_cast<std::size_t>(tx_) * static_cast<std::size_t>(ty_);
        dir_.assign(total, nullptr);
        active_.clear();
        pool_.reset(total, pool, name);
    }

    bool empty() const noexcept { return dir_.empty(); }
    int nx() const noexcept { return nx_; }
    int ny() const noexcept { return ny_; }
    int tx() const noexcept { return tx_; }
    int ty() const noexcept { return ty_; }
    T* const* dir_data() const noexcept { return dir_.data(); }
    T* tile_ptr(int x, int y) noexcept { return dir_[tile_id(x, y)]; }
    const T* tile_ptr(int x, int y) const noexcept { return dir_[tile_id(x, y)]; }

    std::size_t tile_id(int x, int y) const noexcept {
        return static_cast<std::size_t>(y >> kTileShift) * static_cast<std::size_t>(tx_) +
               static_cast<std::size_t>(x >> kTileShift);
    }
    static constexpr std::size_t tile_off(int x, int y) noexcept {
        return static_cast<std::size_t>(((y & kTileMask) << kTileShift) | (x & kTileMask));
    }

    void decode_2d(std::size_t c, int& x, int& y) const noexcept {
        const uint32_t u = static_cast<uint32_t>(c);
        const uint32_t yy = div_x_.div(u);
        y = static_cast<int>(yy);
        x = static_cast<int>(u - yy * static_cast<uint32_t>(nx_));
    }

    const T* try_get(int x, int y) const noexcept {
        const T* t = dir_[tile_id(x, y)];
        return t ? (t + tile_off(x, y)) : nullptr;
    }

    const T& get(int x, int y) const noexcept {
        const T* t = dir_[tile_id(x, y)];
        return t ? t[tile_off(x, y)] : kDefault;
    }

    T* try_get_mut(int x, int y) noexcept {
        T* t = dir_[tile_id(x, y)];
        return t ? (t + tile_off(x, y)) : nullptr;
    }

    T& mut(int x, int y) {
        const std::size_t tid = tile_id(x, y);
        T* t = dir_[tid];
        if (!t) [[unlikely]] t = alloc_tile(tid);
        return t[tile_off(x, y)];
    }

    const T& get_idx(std::size_t c) const noexcept {
        int x, y;
        decode_2d(c, x, y);
        return get(x, y);
    }

    T* try_get_mut_idx(std::size_t c) noexcept {
        int x, y;
        decode_2d(c, x, y);
        return try_get_mut(x, y);
    }

    T& mut_idx(std::size_t c) {
        int x, y;
        decode_2d(c, x, y);
        return mut(x, y);
    }

    template <class Fn>
    void for_each_tile(Fn&& fn) {
        for (uint32_t tid : active_) fn(dir_[tid], kTileCells);
    }

    void clear_values() {
        for (uint32_t tid : active_) std::fill_n(dir_[tid], kTileCells, T{});
    }

    void recycle(std::size_t retain_bytes) noexcept {
        for (uint32_t tid : active_) dir_[tid] = nullptr;
        active_.clear();
        pool_.recycle(retain_bytes);
    }

    std::size_t allocated_tiles() const noexcept { return pool_.allocated_tiles(); }
    std::size_t peak_tiles() const noexcept { return pool_.peak_tiles(); }
    std::size_t total_tiles() const noexcept { return pool_.total_tiles(); }
    std::size_t allocated_bytes() const noexcept { return pool_.allocated_bytes(); }
    std::size_t slab_bytes() const noexcept { return pool_.slab_bytes(); }
    std::size_t dir_bytes() const noexcept { return dir_.capacity() * sizeof(T*); }
    std::size_t recycle_count() const noexcept { return pool_.recycle_count(); }

private:
    KR_NOINLINE T* alloc_tile(std::size_t tid) {
        T* t = pool_.acquire_tile();
        dir_[tid] = t;
        active_.push_back(static_cast<uint32_t>(tid));
        return t;
    }

    inline static const T kDefault{};

    int nx_ = 0, ny_ = 0, tx_ = 0, ty_ = 0;
    FastDiv div_x_;
    std::vector<T*> dir_;
    std::vector<uint32_t> active_;
    PagedTilePool<T> pool_;
};

// -----------------------------------------------------------------------------
// Two-level 32x32 tile-paged 3D grid (per (l, x, y), e.g., NodeRec, OccMemo).
// -----------------------------------------------------------------------------
template <class T>
class PagedGrid3D {
public:
    PagedGrid3D() = default;
    PagedGrid3D(const PagedGrid3D&) = delete;
    PagedGrid3D& operator=(const PagedGrid3D&) = delete;
    PagedGrid3D(PagedGrid3D&&) noexcept = default;
    PagedGrid3D& operator=(PagedGrid3D&&) noexcept = default;
    ~PagedGrid3D() = default;

    void init(int nl, int nx, int ny, PagePool* pool = nullptr, const char* name = "") {
        nl_ = nl;
        nx_ = nx;
        ny_ = ny;
        tx_ = nx > 0 ? ((nx + kTileMask) >> kTileShift) : 0;
        ty_ = ny > 0 ? ((ny + kTileMask) >> kTileShift) : 0;
        tiles_per_layer_ = static_cast<std::size_t>(tx_) * static_cast<std::size_t>(ty_);
        div_x_ = FastDiv(static_cast<uint32_t>(std::max(1, nx)));
        div_y_ = FastDiv(static_cast<uint32_t>(std::max(1, ny)));
        const std::size_t total = static_cast<std::size_t>(std::max(0, nl)) * tiles_per_layer_;
        dir_.assign(total, nullptr);
        active_.clear();
        pool_.reset(total, pool, name);
    }

    bool empty() const noexcept { return dir_.empty(); }
    int nl() const noexcept { return nl_; }
    int nx() const noexcept { return nx_; }
    int ny() const noexcept { return ny_; }
    int tx() const noexcept { return tx_; }
    int ty() const noexcept { return ty_; }
    std::size_t tiles_per_layer() const noexcept { return tiles_per_layer_; }
    T* const* dir_data() const noexcept { return dir_.data(); }

    std::size_t tile_id_2d(int x, int y) const noexcept {
        return static_cast<std::size_t>(y >> kTileShift) * static_cast<std::size_t>(tx_) +
               static_cast<std::size_t>(x >> kTileShift);
    }
    std::size_t tile_id(int l, int x, int y) const noexcept {
        return static_cast<std::size_t>(l) * tiles_per_layer_ + tile_id_2d(x, y);
    }
    static constexpr std::size_t tile_off(int x, int y) noexcept {
        return static_cast<std::size_t>(((y & kTileMask) << kTileShift) | (x & kTileMask));
    }

    void decode_3d(std::size_t idx, int& l, int& x, int& y) const noexcept {
        const uint32_t u = static_cast<uint32_t>(idx);
        const uint32_t q = div_x_.div(u);
        const uint32_t r = div_y_.div(q);
        x = static_cast<int>(u - q * static_cast<uint32_t>(nx_));
        y = static_cast<int>(q - r * static_cast<uint32_t>(ny_));
        l = static_cast<int>(r);
    }

    // Direct pointer to an already-allocated tile (e.g. the tile containing a node popped from
    // the A* open heap). Returns nullptr if the tile has not been materialized yet.
    T* tile_ptr(int l, int x, int y) noexcept { return dir_[tile_id(l, x, y)]; }
    const T* tile_ptr(int l, int x, int y) const noexcept { return dir_[tile_id(l, x, y)]; }

    const T* try_get(int l, int x, int y) const noexcept {
        const T* t = dir_[tile_id(l, x, y)];
        return t ? (t + tile_off(x, y)) : nullptr;
    }

    const T& get(int l, int x, int y) const noexcept {
        const T* t = dir_[tile_id(l, x, y)];
        return t ? t[tile_off(x, y)] : kDefault;
    }

    T* try_get_mut(int l, int x, int y) noexcept {
        T* t = dir_[tile_id(l, x, y)];
        return t ? (t + tile_off(x, y)) : nullptr;
    }

    T& mut(int l, int x, int y) {
        const std::size_t tid = tile_id(l, x, y);
        T* t = dir_[tid];
        if (!t) [[unlikely]] t = alloc_tile(tid);
        return t[tile_off(x, y)];
    }

    // Layer-varying access sharing precomputed (tid2d, off) for via expansion at fixed (x, y).
    const T& get_at_tile(int l, std::size_t tid2d, std::size_t off) const noexcept {
        const T* t = dir_[static_cast<std::size_t>(l) * tiles_per_layer_ + tid2d];
        return t ? t[off] : kDefault;
    }

    T* try_get_mut_at_tile(int l, std::size_t tid2d, std::size_t off) noexcept {
        T* t = dir_[static_cast<std::size_t>(l) * tiles_per_layer_ + tid2d];
        return t ? (t + off) : nullptr;
    }

    T& mut_at_tid(std::size_t tid, std::size_t off) {
        T* t = dir_[tid];
        if (!t) [[unlikely]] t = alloc_tile(tid);
        return t[off];
    }

    T& mut_at_tile(int l, std::size_t tid2d, std::size_t off) {
        return mut_at_tid(static_cast<std::size_t>(l) * tiles_per_layer_ + tid2d, off);
    }

    const T& get_idx(std::size_t idx) const noexcept {
        int l, x, y;
        decode_3d(idx, l, x, y);
        return get(l, x, y);
    }

    T* try_get_mut_idx(std::size_t idx) noexcept {
        int l, x, y;
        decode_3d(idx, l, x, y);
        return try_get_mut(l, x, y);
    }

    T& mut_idx(std::size_t idx) {
        int l, x, y;
        decode_3d(idx, l, x, y);
        return mut(l, x, y);
    }

    template <class Fn>
    void for_each_tile(Fn&& fn) {
        for (uint32_t tid : active_) fn(dir_[tid], kTileCells);
    }

    void clear_values() {
        for (uint32_t tid : active_) std::fill_n(dir_[tid], kTileCells, T{});
    }

    void recycle(std::size_t retain_bytes) noexcept {
        for (uint32_t tid : active_) dir_[tid] = nullptr;
        active_.clear();
        pool_.recycle(retain_bytes);
    }

    std::size_t allocated_tiles() const noexcept { return pool_.allocated_tiles(); }
    std::size_t peak_tiles() const noexcept { return pool_.peak_tiles(); }
    std::size_t total_tiles() const noexcept { return pool_.total_tiles(); }
    std::size_t allocated_bytes() const noexcept { return pool_.allocated_bytes(); }
    std::size_t slab_bytes() const noexcept { return pool_.slab_bytes(); }
    std::size_t dir_bytes() const noexcept { return dir_.capacity() * sizeof(T*); }
    std::size_t recycle_count() const noexcept { return pool_.recycle_count(); }

private:
    KR_NOINLINE T* alloc_tile(std::size_t tid) {
        T* t = pool_.acquire_tile();
        dir_[tid] = t;
        active_.push_back(static_cast<uint32_t>(tid));
        return t;
    }

    inline static const T kDefault{};

    int nl_ = 0, nx_ = 0, ny_ = 0, tx_ = 0, ty_ = 0;
    std::size_t tiles_per_layer_ = 0;
    FastDiv div_x_, div_y_;
    std::vector<T*> dir_;
    std::vector<uint32_t> active_;
    PagedTilePool<T> pool_;
};

#undef KR_NOINLINE

}  // namespace kr::detail
