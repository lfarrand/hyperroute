// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Hybrid flat / two-level 32x32 spatial tile-paged per-worker A* scratch containers
// (plan item 75, Step MC3 / MC3b).
//
// Each container supports two modes selected once at init time:
//   - Flat mode (init_flat): a single contiguous PageVec<T> backed by PagePool, exposed via
//     flat_data() so templated inner loops compile to identical machine code to a raw flat array
//     with zero page-table indirection, zero tile-boundary branches, and zero runtime mode checks.
//   - Tile-paged mode (init): a lightweight pointer directory over 32x32 spatial tiles (1024
//     cells/tile) backed by a slab arena that never invalidates tile pointers on growth:
//       * Untouched tiles stay null; read-only lookups return a static default-constructed T{}
//         without allocating a tile.
//       * Writes lazily materialize a tile from the worker's slab arena, value-initializing each
//         cold tile to T{} on first use.
//       * Inside A*, an interior cell ((x & 31) in [1..30], (y & 31) in [1..30] -- 87.9% of cells)
//         shares its tile pointer with all 8 planar neighbors, avoiding any directory lookup and
//         keeping vertical/diagonal neighbors 512 bytes apart instead of one full board row apart.
//       * Between independent nets, recycle_warm() clears active directory pointers in O(active_tiles)
//         and rewinds the slab cursor without zero-filling previously initialized warm tiles
//         (relying on generation stamps and cleared flag vectors) and without returning retained
//         slabs to the OS below the worker's fair-share cap, eliminating OS page-fault storms.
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
          recycle_count_(o.recycle_count_),
          warm_reuses_(o.warm_reuses_),
          slab_allocs_(o.slab_allocs_),
          slab_frees_(o.slab_frees_) {
        o.slabs_.clear();
        o.cur_slab_ = 0;
        o.cur_tile_ = 0;
        o.allocated_tiles_ = 0;
        o.peak_tiles_ = 0;
        o.total_slab_tiles_ = 0;
        o.total_tiles_ = 0;
        o.recycle_count_ = 0;
        o.warm_reuses_ = 0;
        o.slab_allocs_ = 0;
        o.slab_frees_ = 0;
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
            warm_reuses_ = o.warm_reuses_;
            slab_allocs_ = o.slab_allocs_;
            slab_frees_ = o.slab_frees_;
            o.slabs_.clear();
            o.cur_slab_ = 0;
            o.cur_tile_ = 0;
            o.allocated_tiles_ = 0;
            o.peak_tiles_ = 0;
            o.total_slab_tiles_ = 0;
            o.total_tiles_ = 0;
            o.recycle_count_ = 0;
            o.warm_reuses_ = 0;
            o.slab_allocs_ = 0;
            o.slab_frees_ = 0;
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
        warm_reuses_ = 0;
        slab_allocs_ = 0;
        slab_frees_ = 0;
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
        bool need_init = true;
        if (cur_slab_ < slabs_.size() && cur_tile_ < slabs_[cur_slab_].tiles) {
            Slab& s = slabs_[cur_slab_];
            p = s.data + cur_tile_ * kTileCells;
            need_init = cur_tile_ >= s.initialized;
            ++cur_tile_;
            if (need_init) s.initialized = cur_tile_;
        } else {
            p = acquire_tile_slow(need_init);
        }
        if (need_init) std::fill_n(p, kTileCells, T{});
        else ++warm_reuses_;
        ++allocated_tiles_;
        if (allocated_tiles_ > peak_tiles_) peak_tiles_ = allocated_tiles_;
        return p;
    }

    // Rewind the slab bump cursor and release overflow slabs only when live slab bytes strictly
    // exceed `high_water_bytes` (or `retain_bytes` when `high_water_bytes <= retain_bytes`),
    // trimming back down to `retain_bytes`. Keeps at least one warm slab whenever that first slab
    // fits within `trim_trigger`; if even the first slab exceeds `trim_trigger` (e.g. an
    // undersized pool under 2 MiB large pages, or a zero slab share on an over-budget cap),
    // releases that last slab too so post-recycle storage stays <= `trim_trigger`.
    // When `zero_warm` is true, retained slabs are marked cold so re-acquired tiles are
    // value-initialized to T{}; when `zero_warm` is false (recycle_warm), previously initialized
    // tiles are reused in place without std::fill_n and without VirtualFree/VirtualAlloc churn
    // while live slab bytes stay inside the hysteresis band [retain_bytes .. high_water_bytes].
    void recycle(std::size_t retain_bytes, bool zero_warm = true, std::size_t high_water_bytes = 0) noexcept {
        allocated_tiles_ = 0;
        cur_slab_ = 0;
        cur_tile_ = 0;
        ++recycle_count_;
        const std::size_t trim_trigger = std::max(retain_bytes, high_water_bytes);
        if (!slabs_.empty() && total_slab_tiles_ * kTileBytes > trim_trigger) {
            const std::size_t min_keep = (slabs_.front().tiles * kTileBytes <= trim_trigger) ? 1u : 0u;
            while (slabs_.size() > min_keep && total_slab_tiles_ * kTileBytes > retain_bytes) {
                const Slab s = slabs_.back();
                slabs_.pop_back();
                total_slab_tiles_ -= s.tiles;
                ++slab_frees_;
                const std::size_t bytes = s.tiles * kTileBytes;
                if (s.pooled && pool_) pool_->deallocate(s.data, bytes);
                else ::operator delete(s.data);
            }
        }
        if (zero_warm) {
            for (Slab& s : slabs_) s.initialized = 0;
        }
    }

    void recycle_warm(std::size_t retain_bytes, std::size_t high_water_bytes = 0) noexcept {
        recycle(retain_bytes, false, high_water_bytes);
    }

    template <class Fn>
    void for_each_initialized_tile(Fn&& fn) {
        for (Slab& s : slabs_) {
            if (s.initialized > 0) fn(s.data, s.initialized * kTileCells);
        }
    }

    std::size_t allocated_tiles() const noexcept { return allocated_tiles_; }
    std::size_t peak_tiles() const noexcept { return peak_tiles_; }
    std::size_t total_tiles() const noexcept { return total_tiles_; }
    std::size_t allocated_bytes() const noexcept { return allocated_tiles_ * kTileBytes; }
    std::size_t slab_bytes() const noexcept { return total_slab_tiles_ * kTileBytes; }
    std::size_t slab_count() const noexcept { return slabs_.size(); }
    std::size_t recycle_count() const noexcept { return recycle_count_; }
    std::size_t warm_reuses() const noexcept { return warm_reuses_; }
    std::size_t slab_allocs() const noexcept { return slab_allocs_; }
    std::size_t slab_frees() const noexcept { return slab_frees_; }

private:
    struct Slab {
        T* data = nullptr;
        std::size_t tiles = 0;
        std::size_t initialized = 0;
        bool pooled = false;
    };

    KR_NOINLINE T* acquire_tile_slow(bool& need_init) {
        if (cur_slab_ < slabs_.size() && cur_tile_ >= slabs_[cur_slab_].tiles) {
            ++cur_slab_;
            cur_tile_ = 0;
        }
        if (cur_slab_ < slabs_.size()) {
            Slab& s = slabs_[cur_slab_];
            need_init = s.initialized == 0;
            cur_tile_ = 1;
            if (need_init) s.initialized = 1;
            return s.data;
        }
        allocate_slab();
        cur_slab_ = slabs_.size() - 1;
        Slab& s = slabs_[cur_slab_];
        need_init = true;
        cur_tile_ = 1;
        s.initialized = 1;
        return s.data;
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
        slabs_.push_back(Slab{static_cast<T*>(raw), want, 0, use_pool});
        total_slab_tiles_ += want;
        ++slab_allocs_;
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
    std::size_t warm_reuses_ = 0;
    std::size_t slab_allocs_ = 0;
    std::size_t slab_frees_ = 0;
};

// -----------------------------------------------------------------------------
// Hybrid flat / 2-level 32x32 tile-paged 2D grid (per (x, y), e.g., SiteRec).
// -----------------------------------------------------------------------------
template <class T>
class PagedGrid2D {
public:
    PagedGrid2D() = default;
    PagedGrid2D(const PagedGrid2D&) = delete;
    PagedGrid2D& operator=(const PagedGrid2D&) = delete;

    PagedGrid2D(PagedGrid2D&& o) noexcept
        : nx_(o.nx_),
          ny_(o.ny_),
          tx_(o.tx_),
          ty_(o.ty_),
          total_tiles_(o.total_tiles_),
          flat_(o.flat_),
          div_x_(o.div_x_),
          flat_buf_(std::move(o.flat_buf_)),
          flat_ptr_(flat_buf_.data()),
          dir_(std::move(o.dir_)),
          active_(std::move(o.active_)),
          pool_(std::move(o.pool_)) {
        o.nx_ = o.ny_ = o.tx_ = o.ty_ = 0;
        o.total_tiles_ = 0;
        o.flat_ = false;
        o.flat_ptr_ = nullptr;
    }

    PagedGrid2D& operator=(PagedGrid2D&& o) noexcept {
        if (this != &o) {
            nx_ = o.nx_;
            ny_ = o.ny_;
            tx_ = o.tx_;
            ty_ = o.ty_;
            total_tiles_ = o.total_tiles_;
            flat_ = o.flat_;
            div_x_ = o.div_x_;
            flat_buf_ = std::move(o.flat_buf_);
            flat_ptr_ = flat_buf_.data();
            dir_ = std::move(o.dir_);
            active_ = std::move(o.active_);
            pool_ = std::move(o.pool_);
            o.nx_ = o.ny_ = o.tx_ = o.ty_ = 0;
            o.total_tiles_ = 0;
            o.flat_ = false;
            o.flat_ptr_ = nullptr;
        }
        return *this;
    }

    ~PagedGrid2D() = default;

    void init(int nx, int ny, PagePool* pool = nullptr, const char* name = "") {
        flat_ = false;
        flat_buf_ = PageVec<T>{};
        flat_ptr_ = nullptr;
        nx_ = nx;
        ny_ = ny;
        tx_ = nx > 0 ? ((nx + kTileMask) >> kTileShift) : 0;
        ty_ = ny > 0 ? ((ny + kTileMask) >> kTileShift) : 0;
        div_x_ = FastDiv(static_cast<uint32_t>(std::max(1, nx)));
        total_tiles_ = static_cast<std::size_t>(tx_) * static_cast<std::size_t>(ty_);
        dir_.assign(total_tiles_, nullptr);
        active_.clear();
        pool_.reset(total_tiles_, pool, name);
    }

    void init_flat(int nx, int ny, PagePool* pool = nullptr, const char* name = "") {
        pool_.release_all();
        dir_.clear();
        dir_.shrink_to_fit();
        active_.clear();
        active_.shrink_to_fit();
        flat_ = true;
        nx_ = nx;
        ny_ = ny;
        tx_ = nx > 0 ? ((nx + kTileMask) >> kTileShift) : 0;
        ty_ = ny > 0 ? ((ny + kTileMask) >> kTileShift) : 0;
        div_x_ = FastDiv(static_cast<uint32_t>(std::max(1, nx)));
        total_tiles_ = static_cast<std::size_t>(tx_) * static_cast<std::size_t>(ty_);
        const std::size_t total = static_cast<std::size_t>(std::max(0, nx)) * static_cast<std::size_t>(std::max(0, ny));
        flat_buf_ = PageVec<T>(PageAllocator<T>{pool, name ? name : ""});
        flat_buf_.assign(total, T{});
        flat_ptr_ = flat_buf_.data();
    }

    bool empty() const noexcept { return flat_ ? flat_buf_.empty() : dir_.empty(); }
    bool is_flat() const noexcept { return flat_; }
    T* flat_data() noexcept { return flat_ptr_; }
    const T* flat_data() const noexcept { return flat_ptr_; }
    int nx() const noexcept { return nx_; }
    int ny() const noexcept { return ny_; }
    int tx() const noexcept { return tx_; }
    int ty() const noexcept { return ty_; }
    T* const* dir_data() const noexcept { return dir_.data(); }
    T* tile_ptr(int x, int y) noexcept { return dir_[tile_id(x, y)]; }
    const T* tile_ptr(int x, int y) const noexcept { return dir_[tile_id(x, y)]; }

    std::size_t flat_idx(int x, int y) const noexcept {
        return static_cast<std::size_t>(y) * static_cast<std::size_t>(nx_) + static_cast<std::size_t>(x);
    }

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
        if (flat_) return flat_ptr_ + flat_idx(x, y);
        const T* t = dir_[tile_id(x, y)];
        return t ? (t + tile_off(x, y)) : nullptr;
    }

    const T& get(int x, int y) const noexcept {
        if (flat_) return flat_ptr_[flat_idx(x, y)];
        const T* t = dir_[tile_id(x, y)];
        return t ? t[tile_off(x, y)] : kDefault;
    }

    T* try_get_mut(int x, int y) noexcept {
        if (flat_) return flat_ptr_ + flat_idx(x, y);
        T* t = dir_[tile_id(x, y)];
        return t ? (t + tile_off(x, y)) : nullptr;
    }

    T& mut(int x, int y) {
        if (flat_) return flat_ptr_[flat_idx(x, y)];
        const std::size_t tid = tile_id(x, y);
        T* t = dir_[tid];
        if (!t) [[unlikely]] t = alloc_tile(tid);
        return t[tile_off(x, y)];
    }

    const T& get_idx(std::size_t c) const noexcept {
        if (flat_) return flat_ptr_[c];
        int x, y;
        decode_2d(c, x, y);
        return get(x, y);
    }

    T* try_get_mut_idx(std::size_t c) noexcept {
        if (flat_) return flat_ptr_ + c;
        int x, y;
        decode_2d(c, x, y);
        return try_get_mut(x, y);
    }

    T& mut_idx(std::size_t c) {
        if (flat_) return flat_ptr_[c];
        int x, y;
        decode_2d(c, x, y);
        return mut(x, y);
    }

    template <class Fn>
    void for_each_tile(Fn&& fn) {
        if (flat_) {
            if (!flat_buf_.empty()) fn(flat_ptr_, flat_buf_.size());
            return;
        }
        for (uint32_t tid : active_) fn(dir_[tid], kTileCells);
    }

    template <class Fn>
    void for_each_initialized_tile(Fn&& fn) {
        if (flat_) {
            if (!flat_buf_.empty()) fn(flat_ptr_, flat_buf_.size());
            return;
        }
        pool_.for_each_initialized_tile(std::forward<Fn>(fn));
    }

    void clear_values() {
        if (flat_) {
            std::fill_n(flat_ptr_, flat_buf_.size(), T{});
            return;
        }
        pool_.for_each_initialized_tile([](T* data, std::size_t count) { std::fill_n(data, count, T{}); });
    }

    void recycle(std::size_t retain_bytes, std::size_t high_water_bytes = 0) noexcept {
        if (flat_) return;
        for (uint32_t tid : active_) dir_[tid] = nullptr;
        active_.clear();
        pool_.recycle(retain_bytes, true, high_water_bytes);
    }

    void recycle_warm(std::size_t retain_bytes, std::size_t high_water_bytes = 0) noexcept {
        if (flat_) return;
        for (uint32_t tid : active_) dir_[tid] = nullptr;
        active_.clear();
        pool_.recycle_warm(retain_bytes, high_water_bytes);
    }

    std::size_t allocated_tiles() const noexcept { return flat_ ? 0 : pool_.allocated_tiles(); }
    std::size_t peak_tiles() const noexcept { return flat_ ? 0 : pool_.peak_tiles(); }
    std::size_t total_tiles() const noexcept { return total_tiles_; }
    std::size_t allocated_bytes() const noexcept { return flat_ ? 0 : pool_.allocated_bytes(); }
    std::size_t slab_bytes() const noexcept { return flat_ ? 0 : pool_.slab_bytes(); }
    std::size_t dir_bytes() const noexcept { return flat_ ? 0 : dir_.capacity() * sizeof(T*); }
    std::size_t recycle_count() const noexcept { return flat_ ? 0 : pool_.recycle_count(); }
    std::size_t warm_reuses() const noexcept { return flat_ ? 0 : pool_.warm_reuses(); }
    std::size_t slab_allocs() const noexcept { return flat_ ? 0 : pool_.slab_allocs(); }
    std::size_t slab_frees() const noexcept { return flat_ ? 0 : pool_.slab_frees(); }

private:
    KR_NOINLINE T* alloc_tile(std::size_t tid) {
        T* t = pool_.acquire_tile();
        dir_[tid] = t;
        active_.push_back(static_cast<uint32_t>(tid));
        return t;
    }

    inline static const T kDefault{};

    int nx_ = 0, ny_ = 0, tx_ = 0, ty_ = 0;
    std::size_t total_tiles_ = 0;
    bool flat_ = false;
    FastDiv div_x_;
    PageVec<T> flat_buf_;
    T* flat_ptr_ = nullptr;
    std::vector<T*> dir_;
    std::vector<uint32_t> active_;
    PagedTilePool<T> pool_;
};

// -----------------------------------------------------------------------------
// Hybrid flat / 2-level 32x32 tile-paged 3D grid (per (l, x, y), e.g., NodeRec, OccMemo).
// -----------------------------------------------------------------------------
template <class T>
class PagedGrid3D {
public:
    PagedGrid3D() = default;
    PagedGrid3D(const PagedGrid3D&) = delete;
    PagedGrid3D& operator=(const PagedGrid3D&) = delete;

    PagedGrid3D(PagedGrid3D&& o) noexcept
        : nl_(o.nl_),
          nx_(o.nx_),
          ny_(o.ny_),
          tx_(o.tx_),
          ty_(o.ty_),
          layer_cells_(o.layer_cells_),
          tiles_per_layer_(o.tiles_per_layer_),
          total_tiles_(o.total_tiles_),
          flat_(o.flat_),
          div_x_(o.div_x_),
          div_y_(o.div_y_),
          flat_buf_(std::move(o.flat_buf_)),
          flat_ptr_(flat_buf_.data()),
          dir_(std::move(o.dir_)),
          active_(std::move(o.active_)),
          pool_(std::move(o.pool_)) {
        o.nl_ = o.nx_ = o.ny_ = o.tx_ = o.ty_ = 0;
        o.layer_cells_ = 0;
        o.tiles_per_layer_ = 0;
        o.total_tiles_ = 0;
        o.flat_ = false;
        o.flat_ptr_ = nullptr;
    }

    PagedGrid3D& operator=(PagedGrid3D&& o) noexcept {
        if (this != &o) {
            nl_ = o.nl_;
            nx_ = o.nx_;
            ny_ = o.ny_;
            tx_ = o.tx_;
            ty_ = o.ty_;
            layer_cells_ = o.layer_cells_;
            tiles_per_layer_ = o.tiles_per_layer_;
            total_tiles_ = o.total_tiles_;
            flat_ = o.flat_;
            div_x_ = o.div_x_;
            div_y_ = o.div_y_;
            flat_buf_ = std::move(o.flat_buf_);
            flat_ptr_ = flat_buf_.data();
            dir_ = std::move(o.dir_);
            active_ = std::move(o.active_);
            pool_ = std::move(o.pool_);
            o.nl_ = o.nx_ = o.ny_ = o.tx_ = o.ty_ = 0;
            o.layer_cells_ = 0;
            o.tiles_per_layer_ = 0;
            o.total_tiles_ = 0;
            o.flat_ = false;
            o.flat_ptr_ = nullptr;
        }
        return *this;
    }

    ~PagedGrid3D() = default;

    void init(int nl, int nx, int ny, PagePool* pool = nullptr, const char* name = "") {
        flat_ = false;
        flat_buf_ = PageVec<T>{};
        flat_ptr_ = nullptr;
        nl_ = nl;
        nx_ = nx;
        ny_ = ny;
        layer_cells_ = static_cast<std::size_t>(std::max(0, nx)) * static_cast<std::size_t>(std::max(0, ny));
        tx_ = nx > 0 ? ((nx + kTileMask) >> kTileShift) : 0;
        ty_ = ny > 0 ? ((ny + kTileMask) >> kTileShift) : 0;
        tiles_per_layer_ = static_cast<std::size_t>(tx_) * static_cast<std::size_t>(ty_);
        div_x_ = FastDiv(static_cast<uint32_t>(std::max(1, nx)));
        div_y_ = FastDiv(static_cast<uint32_t>(std::max(1, ny)));
        total_tiles_ = static_cast<std::size_t>(std::max(0, nl)) * tiles_per_layer_;
        dir_.assign(total_tiles_, nullptr);
        active_.clear();
        pool_.reset(total_tiles_, pool, name);
    }

    void init_flat(int nl, int nx, int ny, PagePool* pool = nullptr, const char* name = "") {
        pool_.release_all();
        dir_.clear();
        dir_.shrink_to_fit();
        active_.clear();
        active_.shrink_to_fit();
        flat_ = true;
        nl_ = nl;
        nx_ = nx;
        ny_ = ny;
        layer_cells_ = static_cast<std::size_t>(std::max(0, nx)) * static_cast<std::size_t>(std::max(0, ny));
        tx_ = nx > 0 ? ((nx + kTileMask) >> kTileShift) : 0;
        ty_ = ny > 0 ? ((ny + kTileMask) >> kTileShift) : 0;
        tiles_per_layer_ = static_cast<std::size_t>(tx_) * static_cast<std::size_t>(ty_);
        div_x_ = FastDiv(static_cast<uint32_t>(std::max(1, nx)));
        div_y_ = FastDiv(static_cast<uint32_t>(std::max(1, ny)));
        total_tiles_ = static_cast<std::size_t>(std::max(0, nl)) * tiles_per_layer_;
        const std::size_t total = static_cast<std::size_t>(std::max(0, nl)) * layer_cells_;
        flat_buf_ = PageVec<T>(PageAllocator<T>{pool, name ? name : ""});
        flat_buf_.assign(total, T{});
        flat_ptr_ = flat_buf_.data();
    }

    bool empty() const noexcept { return flat_ ? flat_buf_.empty() : dir_.empty(); }
    bool is_flat() const noexcept { return flat_; }
    T* flat_data() noexcept { return flat_ptr_; }
    const T* flat_data() const noexcept { return flat_ptr_; }
    int nl() const noexcept { return nl_; }
    int nx() const noexcept { return nx_; }
    int ny() const noexcept { return ny_; }
    int tx() const noexcept { return tx_; }
    int ty() const noexcept { return ty_; }
    std::size_t tiles_per_layer() const noexcept { return tiles_per_layer_; }
    T* const* dir_data() const noexcept { return dir_.data(); }

    std::size_t flat_idx(int l, int x, int y) const noexcept {
        return static_cast<std::size_t>(l) * layer_cells_ +
               static_cast<std::size_t>(y) * static_cast<std::size_t>(nx_) + static_cast<std::size_t>(x);
    }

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
        if (flat_) return flat_ptr_ + flat_idx(l, x, y);
        const T* t = dir_[tile_id(l, x, y)];
        return t ? (t + tile_off(x, y)) : nullptr;
    }

    const T& get(int l, int x, int y) const noexcept {
        if (flat_) return flat_ptr_[flat_idx(l, x, y)];
        const T* t = dir_[tile_id(l, x, y)];
        return t ? t[tile_off(x, y)] : kDefault;
    }

    T* try_get_mut(int l, int x, int y) noexcept {
        if (flat_) return flat_ptr_ + flat_idx(l, x, y);
        T* t = dir_[tile_id(l, x, y)];
        return t ? (t + tile_off(x, y)) : nullptr;
    }

    T& mut(int l, int x, int y) {
        if (flat_) return flat_ptr_[flat_idx(l, x, y)];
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
        if (flat_) return flat_ptr_[idx];
        int l, x, y;
        decode_3d(idx, l, x, y);
        return get(l, x, y);
    }

    T* try_get_mut_idx(std::size_t idx) noexcept {
        if (flat_) return flat_ptr_ + idx;
        int l, x, y;
        decode_3d(idx, l, x, y);
        return try_get_mut(l, x, y);
    }

    T& mut_idx(std::size_t idx) {
        if (flat_) return flat_ptr_[idx];
        int l, x, y;
        decode_3d(idx, l, x, y);
        return mut(l, x, y);
    }

    template <class Fn>
    void for_each_tile(Fn&& fn) {
        if (flat_) {
            if (!flat_buf_.empty()) fn(flat_ptr_, flat_buf_.size());
            return;
        }
        for (uint32_t tid : active_) fn(dir_[tid], kTileCells);
    }

    template <class Fn>
    void for_each_initialized_tile(Fn&& fn) {
        if (flat_) {
            if (!flat_buf_.empty()) fn(flat_ptr_, flat_buf_.size());
            return;
        }
        pool_.for_each_initialized_tile(std::forward<Fn>(fn));
    }

    void clear_values() {
        if (flat_) {
            std::fill_n(flat_ptr_, flat_buf_.size(), T{});
            return;
        }
        pool_.for_each_initialized_tile([](T* data, std::size_t count) { std::fill_n(data, count, T{}); });
    }

    void recycle(std::size_t retain_bytes, std::size_t high_water_bytes = 0) noexcept {
        if (flat_) return;
        for (uint32_t tid : active_) dir_[tid] = nullptr;
        active_.clear();
        pool_.recycle(retain_bytes, true, high_water_bytes);
    }

    void recycle_warm(std::size_t retain_bytes, std::size_t high_water_bytes = 0) noexcept {
        if (flat_) return;
        for (uint32_t tid : active_) dir_[tid] = nullptr;
        active_.clear();
        pool_.recycle_warm(retain_bytes, high_water_bytes);
    }

    std::size_t allocated_tiles() const noexcept { return flat_ ? 0 : pool_.allocated_tiles(); }
    std::size_t peak_tiles() const noexcept { return flat_ ? 0 : pool_.peak_tiles(); }
    std::size_t total_tiles() const noexcept { return total_tiles_; }
    std::size_t allocated_bytes() const noexcept { return flat_ ? 0 : pool_.allocated_bytes(); }
    std::size_t slab_bytes() const noexcept { return flat_ ? 0 : pool_.slab_bytes(); }
    std::size_t dir_bytes() const noexcept { return flat_ ? 0 : dir_.capacity() * sizeof(T*); }
    std::size_t recycle_count() const noexcept { return flat_ ? 0 : pool_.recycle_count(); }
    std::size_t warm_reuses() const noexcept { return flat_ ? 0 : pool_.warm_reuses(); }
    std::size_t slab_allocs() const noexcept { return flat_ ? 0 : pool_.slab_allocs(); }
    std::size_t slab_frees() const noexcept { return flat_ ? 0 : pool_.slab_frees(); }

private:
    KR_NOINLINE T* alloc_tile(std::size_t tid) {
        T* t = pool_.acquire_tile();
        dir_[tid] = t;
        active_.push_back(static_cast<uint32_t>(tid));
        return t;
    }

    inline static const T kDefault{};

    int nl_ = 0, nx_ = 0, ny_ = 0, tx_ = 0, ty_ = 0;
    std::size_t layer_cells_ = 0;
    std::size_t tiles_per_layer_ = 0;
    std::size_t total_tiles_ = 0;
    bool flat_ = false;
    FastDiv div_x_, div_y_;
    PageVec<T> flat_buf_;
    T* flat_ptr_ = nullptr;
    std::vector<T*> dir_;
    std::vector<uint32_t> active_;
    PagedTilePool<T> pool_;
};

// -----------------------------------------------------------------------------
// Paged-scratch worker-count and hysteresis retention planner (Step MC9 fix for S14).
// -----------------------------------------------------------------------------
// `max_scratch_mb` is a soft concurrency and slab-retention budget with a 1-worker floor
// (matching RouterOptions::max_scratch_mb, which caps concurrency without refusing to route a
// board):
//   - Sizes paged worker concurrency continuously from actual per-worker pointer directory bytes,
//     coarse-corridor arrays, and a realistic per-worker warm-slab working set.
//   - Charges B=4 CoarseHeuristic (heur) and Stage-2 FineBackwardHeuristic (fheur, including its
//     hysteresis high-water headroom) once on ctx_[0] when worker contexts never invoke them, and
//     per worker when worker contexts can initialize them (--wide-batch or boxed-in via pockets).
//   - When fixed tables for the chosen worker count fit within `max_scratch_mb`
//     (`fixed_exceeds_budget == false`), reserves hysteresis headroom strictly inside each worker's
//     fair share so aggregate fixed tables + post-recycle high-water retention across all pools
//     (ordinary or 2 MiB large-page) stays <= `max_scratch_mb`.
//   - When fixed tables for even 1 worker exceed `max_scratch_mb` (`fixed_exceeds_budget == true`),
//     flags `fixed_exceeds_budget`, caps concurrency to 1 worker, activates paged mode to avoid
//     allocating the much larger flat grid, and clamps slab high-water limits to 0 so touched
//     slabs are released on recycle rather than retained.
struct PagedScratchInput {
    int nl = 0;
    int nx = 0;
    int ny = 0;
    int cf = 0;
    int cnx = 0;
    int cny = 0;
    int hsx = 0;
    int hsy = 0;
    int occ_tables = 0;
    int want = 1;
    double max_scratch_mb = 2048.0;
    bool force_paged = false;
    bool global_route = false;
    bool worker_heur = false;  // true when workers 1..N-1 may allocate cx.heur / cx.fheur
    bool paged_coarse_heur = true;  // tile-paged CoarseHeuristic + hterm_sq with shared static tables
    std::size_t node_sizeof = 16;
    std::size_t site_sizeof = 8;
    std::size_t occ_sizeof = 8;
    std::size_t forbid_sizeof = 4;
    std::size_t fheur_sizeof = 8;
};

struct PagedScratchLimits {
    std::size_t node_recycle_tiles = 1;
    std::size_t node_retain_bytes = 0;
    std::size_t node_high_water_bytes = 0;
    std::size_t site_recycle_tiles = 1;
    std::size_t site_retain_bytes = 0;
    std::size_t site_high_water_bytes = 0;
    std::size_t occ_recycle_tiles = 1;
    std::size_t occ_retain_bytes = 0;
    std::size_t occ_high_water_bytes = 0;
    std::size_t forbid_recycle_tiles = 1;
    std::size_t forbid_retain_bytes = 0;
    std::size_t forbid_high_water_bytes = 0;
    std::size_t heur_recycle_tiles = 1;
    std::size_t heur_retain_bytes = 0;
    std::size_t heur_high_water_bytes = 0;
    std::size_t fheur_recycle_tiles = 1;
    std::size_t fheur_retain_bytes = 0;
    std::size_t fheur_high_water_bytes = 0;
};

struct PagedScratchPlan {
    bool use_paged = false;
    bool fixed_exceeds_budget = false;
    int flat_fit = 1;
    int paged_fit = 1;
    int workers = 1;
    std::size_t dir_bytes_per_ctx = 0;
    std::size_t coarse_bytes_per_ctx = 0;
    std::size_t heur_bytes_per_ctx = 0;
    std::size_t ctx0_fixed_bytes = 0;
    std::size_t worker_fixed_bytes = 0;
    std::size_t per_ctx_estimate_bytes = 0;
    PagedScratchLimits ctx0_limits;
    PagedScratchLimits worker_limits;
};

inline PagedScratchLimits make_paged_scratch_limits(std::size_t slab_share_bytes, std::size_t tiles_3d,
                                                    std::size_t tiles_2d, int occ_tables,
                                                    std::size_t node_sizeof, std::size_t site_sizeof,
                                                    std::size_t occ_sizeof, std::size_t forbid_sizeof,
                                                    std::size_t fheur_sizeof, std::size_t fheur_budget_bytes,
                                                    std::size_t heur_full_bytes = 0,
                                                    std::size_t heur_budget_bytes = 0) noexcept {
    const std::size_t node_tile_b = kTileCells * std::max<std::size_t>(1, node_sizeof);
    const std::size_t site_tile_b = kTileCells * std::max<std::size_t>(1, site_sizeof);
    const std::size_t occ_tile_b = kTileCells * std::max<std::size_t>(1, occ_sizeof);
    const std::size_t forbid_tile_b = kTileCells * std::max<std::size_t>(1, forbid_sizeof);
    const std::size_t fheur_tile_b = kTileCells * std::max<std::size_t>(1, fheur_sizeof);

    // Maximum possible paged slab bytes for each container (padded to 32x32 tiles).
    const std::size_t full_nodes = tiles_3d * node_tile_b;
    const std::size_t full_sites = tiles_2d * site_tile_b;
    const std::size_t full_occ = tiles_3d * occ_tile_b;
    const std::size_t full_forbid = tiles_3d * forbid_tile_b;
    const std::size_t full_fheur = tiles_3d * fheur_tile_b;

    // Partition `slab_share_bytes` as the high-water ceiling across active pools (sum <= 100%)
    // without inflating undersized pools above their share (PagedTilePool::recycle() releases
    // even the last slab when first_slab_bytes > high_water_bytes, e.g. under 2 MiB large pages).
    // Reserve 1/5 of each pool's high-water cap as hysteresis headroom:
    //   retain_bytes = (4/5) * high_water_bytes  =>  high_water_bytes = 1.25x retain_bytes,
    // strictly inside `slab_share_bytes` so aggregate high-water retention never exceeds budget.
    const std::size_t raw_nodes_hw = occ_tables > 0 ? (slab_share_bytes * 74u) / 100u : (slab_share_bytes * 81u) / 100u;
    const std::size_t raw_sites_hw = (slab_share_bytes * 16u) / 100u;
    const std::size_t raw_occ_hw =
        occ_tables > 0 ? ((slab_share_bytes * 7u) / 100u) / static_cast<std::size_t>(occ_tables) : 0u;
    const std::size_t raw_forbid_hw = (slab_share_bytes * 3u) / 100u;

    auto cap_full = [](std::size_t want_b, std::size_t full_b) noexcept -> std::size_t {
        return full_b == 0 ? 0u : std::min(want_b, full_b);
    };
    auto low_water = [](std::size_t hw_b, std::size_t full_b, std::size_t min_b) noexcept -> std::size_t {
        const std::size_t target = (hw_b * 4u) / 5u;
        const std::size_t lo = full_b == 0 ? 0u : std::min(min_b, full_b);
        return hw_b >= lo ? std::min(hw_b, std::max(lo, target)) : target;
    };
    // Rewind the tile directory at 1/4 of high_water_bytes so consecutive medium nets start at
    // slab offset 0 and reuse warm slabs in place instead of stacking past high_water_bytes.
    // Rewinding below high_water_bytes performs zero OS frees and zero zero-fills.
    auto recycle_tiles_for = [](std::size_t hw_b, std::size_t tile_b) noexcept -> std::size_t {
        return std::max<std::size_t>(1, (hw_b / 4u) / std::max<std::size_t>(1, tile_b));
    };

    PagedScratchLimits lim;
    lim.node_high_water_bytes = cap_full(raw_nodes_hw, full_nodes);
    lim.node_retain_bytes = low_water(lim.node_high_water_bytes, full_nodes, node_tile_b * 4u);
    lim.node_recycle_tiles = recycle_tiles_for(lim.node_high_water_bytes, node_tile_b);

    lim.site_high_water_bytes = cap_full(raw_sites_hw, full_sites);
    lim.site_retain_bytes = low_water(lim.site_high_water_bytes, full_sites, site_tile_b * 4u);
    lim.site_recycle_tiles = recycle_tiles_for(lim.site_high_water_bytes, site_tile_b);

    lim.occ_high_water_bytes = cap_full(raw_occ_hw, full_occ);
    lim.occ_retain_bytes = low_water(lim.occ_high_water_bytes, full_occ, occ_tile_b * 4u);
    lim.occ_recycle_tiles = recycle_tiles_for(lim.occ_high_water_bytes, occ_tile_b);

    lim.forbid_high_water_bytes = cap_full(raw_forbid_hw, full_forbid);
    lim.forbid_retain_bytes = low_water(lim.forbid_high_water_bytes, full_forbid, forbid_tile_b * 4u);
    lim.forbid_recycle_tiles = recycle_tiles_for(lim.forbid_high_water_bytes, forbid_tile_b);

    const std::size_t heur_tile_b = kTileCells * 16u;
    lim.heur_high_water_bytes = cap_full(heur_budget_bytes, heur_full_bytes);
    lim.heur_retain_bytes = low_water(lim.heur_high_water_bytes, heur_full_bytes, heur_tile_b * 4u);
    lim.heur_recycle_tiles = recycle_tiles_for(lim.heur_high_water_bytes, heur_tile_b);

    lim.fheur_high_water_bytes = cap_full(fheur_budget_bytes, full_fheur);
    lim.fheur_retain_bytes = low_water(lim.fheur_high_water_bytes, full_fheur, fheur_tile_b * 4u);
    lim.fheur_recycle_tiles = recycle_tiles_for(lim.fheur_high_water_bytes, fheur_tile_b);
    return lim;
}

inline PagedScratchPlan plan_paged_scratch(const PagedScratchInput& in) noexcept {
    constexpr std::size_t kNodeWorkingSetBytes = 54u * 1024u * 1024u;
    constexpr std::size_t kSiteWorkingSetBytes = 8u * 1024u * 1024u;
    constexpr std::size_t kOccWorkingSetBytes = 4u * 1024u * 1024u;
    constexpr std::size_t kForbidWorkingSetBytes = 2u * 1024u * 1024u;
    // Bounded tile-paged B=4 CoarseHeuristic + hterm_sq high-water budget (4 MiB per heuristic
    // context, eliminating ~123-141 MiB/worker flat duplication on video-4x / video-16x).
    constexpr std::size_t kHeurHighWaterBytes = 4u * 1024u * 1024u;
    // Stage-2 fheur high-water budget (10 MiB on ctx_[0]; 4 MiB on worker contexts 1..N-1 when
    // paged coarse heuristics are active so 16 workers fit inside 2 GiB even with 2 occ tables).
    constexpr std::size_t kFheurHighWaterBytes = 10u * 1024u * 1024u;
    constexpr std::size_t kWorkerFheurHighWaterBytes = 4u * 1024u * 1024u;

    PagedScratchPlan out;
    const int want = std::max(1, in.want);
    const std::size_t nl = static_cast<std::size_t>(std::max(0, in.nl));
    const std::size_t nx = static_cast<std::size_t>(std::max(0, in.nx));
    const std::size_t ny = static_cast<std::size_t>(std::max(0, in.ny));
    const std::size_t layer_cells = nx * ny;
    const std::size_t n = nl * layer_cells;
    const int occ_tables = std::max(0, in.occ_tables);

    const double flat_per_ctx = static_cast<double>(n) * static_cast<double>(in.node_sizeof) +
                                static_cast<double>(layer_cells) * static_cast<double>(in.site_sizeof) +
                                static_cast<double>(n) * static_cast<double>(in.occ_sizeof) * occ_tables;
    const double paged_budget = std::max(0.0, in.max_scratch_mb) * 1048576.0;
    const double flat_budget = paged_budget - static_cast<double>(n) * 14.0;
    out.flat_fit = flat_per_ctx > 0.0 ? static_cast<int>(std::max(1.0, flat_budget / flat_per_ctx)) : want;

    const std::size_t tx = nx > 0 ? ((nx + static_cast<std::size_t>(kTileMask)) >> kTileShift) : 0;
    const std::size_t ty = ny > 0 ? ((ny + static_cast<std::size_t>(kTileMask)) >> kTileShift) : 0;
    const std::size_t tiles_2d = tx * ty;
    const std::size_t tiles_3d = nl * tiles_2d;

    // Exact per-worker pointer directory bytes (nodes + sites + occ_memo[occ_tables] + forbid).
    const std::size_t dir_bytes =
        (tiles_3d * static_cast<std::size_t>(2 + occ_tables) + tiles_2d) * sizeof(void*);
    out.dir_bytes_per_ctx = dir_bytes;

    // Exact per-worker coarse corridor scratch allocated by init_ctx() when cf > 0.
    std::size_t coarse_bytes = 0;
    if (in.cf > 0 && in.cnx > 0 && in.cny > 0) {
        const std::size_t cplane = static_cast<std::size_t>(in.cnx) * static_cast<std::size_t>(in.cny);
        const std::size_t cn = nl * cplane;
        coarse_bytes = cn * (sizeof(float) + sizeof(int) + 2u * sizeof(uint32_t)) +
                       cplane * (sizeof(uint32_t) + (in.global_route ? sizeof(uint64_t) : 0u));
    }
    out.coarse_bytes_per_ctx = coarse_bytes;

    // B=4 CoarseHeuristic + hterm_sq + Stage-2 fheur high-water footprint per heuristic-capable
    // context. When paged_coarse_heur is enabled (item 95), CoarseHeuristic uses 32x32 tile-paged
    // corners (8 B/corner), packed squares (16 B/square), and tile-paged hterm_sq (4 B/square)
    // backed by shared read-only static tables, bounding each context to its tiny tile directories
    // plus at most kHeurHighWaterBytes of warm slabs. When paged_coarse_heur is false, flat dense
    // arrays are accounted for directly (legacy comparison mode).
    std::size_t heur_bytes = 0;
    std::size_t heur_full_slabs = 0;
    std::size_t heur_slab_est = 0;
    if (nl > 0 && nx > 0 && ny > 0 && in.hsx > 0 && in.hsy > 0) {
        const std::size_t hsx_u = static_cast<std::size_t>(in.hsx);
        const std::size_t hsy_u = static_cast<std::size_t>(in.hsy);
        if (in.paged_coarse_heur) {
            const std::size_t htx_v = ((hsx_u + 1u) + static_cast<std::size_t>(kTileMask)) >> kTileShift;
            const std::size_t hty_v = ((hsy_u + 1u) + static_cast<std::size_t>(kTileMask)) >> kTileShift;
            const std::size_t htx_s = (hsx_u + static_cast<std::size_t>(kTileMask)) >> kTileShift;
            const std::size_t hty_s = (hsy_u + static_cast<std::size_t>(kTileMask)) >> kTileShift;
            const std::size_t v_tiles = nl * htx_v * hty_v;
            const std::size_t s_tiles = nl * htx_s * hty_s;
            const std::size_t heur_dir_bytes = (v_tiles + 2u * s_tiles) * sizeof(void*);
            heur_full_slabs = v_tiles * kTileCells * 8u + s_tiles * kTileCells * 20u;
            heur_slab_est = std::min(heur_full_slabs, kHeurHighWaterBytes);
            heur_bytes = heur_dir_bytes + heur_slab_est;
        } else {
            const std::size_t h_corners = nl * (hsx_u + 1u) * (hsy_u + 1u) * 8u;
            const std::size_t h_squares = nl * hsx_u * hsy_u * 32u;
            heur_bytes = h_corners + h_squares;
        }
    }
    const std::size_t full_fheur = tiles_3d * kTileCells * std::max<std::size_t>(1, in.fheur_sizeof);
    const std::size_t ctx0_fheur_slab_est = std::min(full_fheur, kFheurHighWaterBytes);
    const std::size_t worker_fheur_slab_est =
        (in.worker_heur && in.paged_coarse_heur) ? std::min(full_fheur, kWorkerFheurHighWaterBytes) : ctx0_fheur_slab_est;
    const std::size_t ctx0_fheur_est = ctx0_fheur_slab_est + tiles_3d * sizeof(void*);
    const std::size_t worker_fheur_est = worker_fheur_slab_est + tiles_3d * sizeof(void*);
    out.heur_bytes_per_ctx = heur_bytes + worker_fheur_est;

    // Under default routing (worker_heur == false), only ctx_[0] executes post-negotiation
    // searches, so heur + fheur are charged once. Under --wide-batch or boxed-in via pockets
    // (worker_heur == true), worker contexts can lazily allocate cx.heur / cx.fheur too, so
    // every worker context accounts for them in concurrency and retention budgets (plus ctx_[0]'s
    // extra Stage-2 fheur headroom when ctx0_fheur_est > worker_fheur_est).
    const std::size_t ctx0_fixed =
        in.worker_heur ? (ctx0_fheur_est - worker_fheur_est) : (heur_bytes + ctx0_fheur_est);
    const std::size_t worker_fixed = dir_bytes + coarse_bytes + (in.worker_heur ? (heur_bytes + worker_fheur_est) : 0u);
    out.ctx0_fixed_bytes = ctx0_fixed;
    out.worker_fixed_bytes = worker_fixed;

    // Continuous, monotonic per-worker warm-slab working set, capped by the actual flat size on
    // small grids (no discontinuous step cliff across medium-to-large board dimensions).
    const std::size_t nodes_est = std::min(n * in.node_sizeof, kNodeWorkingSetBytes);
    const std::size_t sites_est = std::min(layer_cells * in.site_sizeof, kSiteWorkingSetBytes);
    const std::size_t occ_est = static_cast<std::size_t>(occ_tables) * std::min(n * in.occ_sizeof, kOccWorkingSetBytes);
    const std::size_t forbid_est = std::min(n * in.forbid_sizeof, kForbidWorkingSetBytes);
    const std::size_t per_ctx = worker_fixed + nodes_est + sites_est + occ_est + forbid_est;
    out.per_ctx_estimate_bytes = per_ctx;

    const double avail_for_workers = std::max(0.0, paged_budget - static_cast<double>(ctx0_fixed));
    out.paged_fit = per_ctx > 0 ? static_cast<int>(std::max(1.0, avail_for_workers / static_cast<double>(per_ctx))) : want;

    // Select paged scratch whenever flat cannot fit `want` workers, OR even for `want == 1`
    // whenever a single flat context would itself exceed `max_scratch_mb` (without gating on
    // `per_ctx < flat_per_ctx`, since `per_ctx` includes forbid/coarse/heuristic costs absent
    // from `flat_per_ctx`). Guarding on `dir_bytes < flat_per_ctx` avoids paging degenerate
    // tiny grids whose pointer directory alone would exceed the flat array.
    const bool flat_single_exceeds_budget =
        flat_per_ctx > paged_budget && static_cast<double>(dir_bytes) < flat_per_ctx;
    const bool want_paged = in.force_paged || (out.flat_fit < want) || flat_single_exceeds_budget;
    if (want_paged && (in.force_paged || out.paged_fit > out.flat_fit || flat_single_exceeds_budget)) {
        out.use_paged = true;
        out.workers = std::max(1, std::min({want, out.paged_fit, 256}));
    } else {
        out.use_paged = false;
        out.workers = std::max(1, std::min({want, out.flat_fit, 256}));
    }

    // Fair-share high-water slab budget across all active workers, bounded by max_scratch_mb
    // minus all fixed non-paged / heuristic tables. If fixed tables for even 1 worker exceed
    // max_scratch_mb, flag `fixed_exceeds_budget` and clamp slab retention shares to 0.
    // Otherwise give ctx_[0] (which executes serial endgame / fallback / repair phases) 2x a
    // worker's weight (2 / (N + 1)) while workers 1..N-1 split the remaining share evenly.
    const double fixed_total = static_cast<double>(ctx0_fixed) +
                               static_cast<double>(out.workers) * static_cast<double>(worker_fixed);
    out.fixed_exceeds_budget = fixed_total > paged_budget;
    const double avail_slabs = std::max(0.0, paged_budget - fixed_total);
    std::size_t ctx0_share = 0;
    std::size_t worker_share = 0;
    if (out.workers <= 1) {
        ctx0_share = static_cast<std::size_t>(avail_slabs);
        worker_share = ctx0_share;
    } else {
        const std::size_t full_ctx_slabs =
            tiles_3d * kTileCells * (in.node_sizeof + static_cast<std::size_t>(occ_tables) * in.occ_sizeof + in.forbid_sizeof) +
            tiles_2d * kTileCells * in.site_sizeof;
        const double weight_sum = static_cast<double>(out.workers + 1);  // 2 for ctx_[0] + 1 each for 1..N-1
        const double desired_ctx0 = std::min(static_cast<double>(full_ctx_slabs),
                                             avail_slabs * (2.0 / weight_sum));
        ctx0_share = static_cast<std::size_t>(desired_ctx0);
        const double rem = std::max(0.0, avail_slabs - desired_ctx0);
        worker_share = static_cast<std::size_t>(rem / static_cast<double>(out.workers - 1));
    }
    const std::size_t ctx0_fheur_budget = out.fixed_exceeds_budget ? 0u : ctx0_fheur_slab_est;
    const std::size_t worker_fheur_budget = out.fixed_exceeds_budget ? 0u : worker_fheur_slab_est;
    const std::size_t heur_budget = out.fixed_exceeds_budget ? 0u : (in.paged_coarse_heur ? heur_slab_est : 0u);
    out.ctx0_limits = make_paged_scratch_limits(ctx0_share, tiles_3d, tiles_2d, occ_tables, in.node_sizeof,
                                                in.site_sizeof, in.occ_sizeof, in.forbid_sizeof, in.fheur_sizeof,
                                                ctx0_fheur_budget, heur_full_slabs, heur_budget);
    out.worker_limits = make_paged_scratch_limits(worker_share, tiles_3d, tiles_2d, occ_tables, in.node_sizeof,
                                                  in.site_sizeof, in.occ_sizeof, in.forbid_sizeof, in.fheur_sizeof,
                                                  worker_fheur_budget, heur_full_slabs, heur_budget);
    return out;
}

#undef KR_NOINLINE

}  // namespace kr::detail
