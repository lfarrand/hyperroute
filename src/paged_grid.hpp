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

    // Rewind the slab bump cursor and release any temporary overflow slabs above `retain_bytes`
    // (always keeping at least one slab if any was allocated). When `zero_warm` is true, retained
    // slabs are marked cold so re-acquired tiles are value-initialized to T{}; when `zero_warm` is
    // false (recycle_warm), previously initialized tiles are reused in place without std::fill_n.
    void recycle(std::size_t retain_bytes, bool zero_warm = true) noexcept {
        allocated_tiles_ = 0;
        cur_slab_ = 0;
        cur_tile_ = 0;
        ++recycle_count_;
        while (slabs_.size() > 1 && total_slab_tiles_ * kTileBytes > retain_bytes) {
            const Slab s = slabs_.back();
            slabs_.pop_back();
            total_slab_tiles_ -= s.tiles;
            ++slab_frees_;
            const std::size_t bytes = s.tiles * kTileBytes;
            if (s.pooled && pool_) pool_->deallocate(s.data, bytes);
            else ::operator delete(s.data);
        }
        if (zero_warm) {
            for (Slab& s : slabs_) s.initialized = 0;
        }
    }

    void recycle_warm(std::size_t retain_bytes) noexcept { recycle(retain_bytes, false); }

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

    void recycle(std::size_t retain_bytes) noexcept {
        if (flat_) return;
        for (uint32_t tid : active_) dir_[tid] = nullptr;
        active_.clear();
        pool_.recycle(retain_bytes, true);
    }

    void recycle_warm(std::size_t retain_bytes) noexcept {
        if (flat_) return;
        for (uint32_t tid : active_) dir_[tid] = nullptr;
        active_.clear();
        pool_.recycle_warm(retain_bytes);
    }

    std::size_t allocated_tiles() const noexcept { return flat_ ? 0 : pool_.allocated_tiles(); }
    std::size_t peak_tiles() const noexcept { return flat_ ? 0 : pool_.peak_tiles(); }
    std::size_t total_tiles() const noexcept { return total_tiles_; }
    std::size_t allocated_bytes() const noexcept { return flat_ ? 0 : pool_.allocated_bytes(); }
    std::size_t slab_bytes() const noexcept { return flat_ ? 0 : pool_.slab_bytes(); }
    std::size_t dir_bytes() const noexcept { return flat_ ? 0 : dir_.capacity() * sizeof(T*); }
    std::size_t recycle_count() const noexcept { return flat_ ? 0 : pool_.recycle_count(); }
    std::size_t warm_reuses() const noexcept { return flat_ ? 0 : pool_.warm_reuses(); }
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

    void recycle(std::size_t retain_bytes) noexcept {
        if (flat_) return;
        for (uint32_t tid : active_) dir_[tid] = nullptr;
        active_.clear();
        pool_.recycle(retain_bytes, true);
    }

    void recycle_warm(std::size_t retain_bytes) noexcept {
        if (flat_) return;
        for (uint32_t tid : active_) dir_[tid] = nullptr;
        active_.clear();
        pool_.recycle_warm(retain_bytes);
    }

    std::size_t allocated_tiles() const noexcept { return flat_ ? 0 : pool_.allocated_tiles(); }
    std::size_t peak_tiles() const noexcept { return flat_ ? 0 : pool_.peak_tiles(); }
    std::size_t total_tiles() const noexcept { return total_tiles_; }
    std::size_t allocated_bytes() const noexcept { return flat_ ? 0 : pool_.allocated_bytes(); }
    std::size_t slab_bytes() const noexcept { return flat_ ? 0 : pool_.slab_bytes(); }
    std::size_t dir_bytes() const noexcept { return flat_ ? 0 : dir_.capacity() * sizeof(T*); }
    std::size_t recycle_count() const noexcept { return flat_ ? 0 : pool_.recycle_count(); }
    std::size_t warm_reuses() const noexcept { return flat_ ? 0 : pool_.warm_reuses(); }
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

#undef KR_NOINLINE

}  // namespace kr::detail
