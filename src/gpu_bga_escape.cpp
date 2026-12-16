// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 84 (Step GPU2 — Phase 1): CPU-authoritative, GPU-advisory batched dense multi-BGA
// escape (CERT-style candidate enumeration & fixed-point SoA scoring), performance-driven
// multi-layer assignment (GAP-LA), and synthetic 8-16-layer carrier stress generator + census.

#include "kr/gpu_bga_escape.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "kr/via_spans.hpp"
#include "obstacles.hpp"

namespace kr {

namespace {

// ---------------------------------------------------------------------------
// Deterministic self-contained SHA-256 (FIPS 180-4) for bit-exact 1t == Nt
// verification across MSVC, Clang and GCC with zero external dependencies.
// ---------------------------------------------------------------------------
class Sha256 {
public:
    void update(const void* data, std::size_t len) {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < len; ++i) {
            buf_[buf_len_++] = bytes[i];
            if (buf_len_ == 64) {
                compress(buf_);
                total_bits_ += 512;
                buf_len_ = 0;
            }
        }
    }

    void update_i64(std::int64_t v) {
        std::uint64_t u = static_cast<std::uint64_t>(v);
        std::uint8_t b[8];
        for (int i = 0; i < 8; ++i) b[i] = static_cast<std::uint8_t>((u >> (8 * i)) & 0xFFu);
        update(b, 8);
    }

    void update_i32(std::int32_t v) {
        std::uint32_t u = static_cast<std::uint32_t>(v);
        std::uint8_t b[4];
        for (int i = 0; i < 4; ++i) b[i] = static_cast<std::uint8_t>((u >> (8 * i)) & 0xFFu);
        update(b, 4);
    }

    std::string hex() {
        total_bits_ += static_cast<std::uint64_t>(buf_len_) * 8u;
        buf_[buf_len_++] = 0x80u;
        if (buf_len_ > 56) {
            while (buf_len_ < 64) buf_[buf_len_++] = 0u;
            compress(buf_);
            buf_len_ = 0;
        }
        while (buf_len_ < 56) buf_[buf_len_++] = 0u;
        for (int i = 7; i >= 0; --i) {
            buf_[buf_len_++] = static_cast<std::uint8_t>((total_bits_ >> (8 * i)) & 0xFFu);
        }
        compress(buf_);

        static constexpr char kHex[] = "0123456789abcdef";
        std::string out;
        out.reserve(64);
        for (std::uint32_t word : state_) {
            for (int shift = 28; shift >= 0; shift -= 4) {
                out.push_back(kHex[(word >> shift) & 0xFu]);
            }
        }
        return out;
    }

private:
    static constexpr std::uint32_t rotr(std::uint32_t x, unsigned n) {
        return (x >> n) | (x << (32u - n));
    }

    void compress(const std::uint8_t block[64]) {
        static constexpr std::uint32_t kK[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
            0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
            0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
            0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
            0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
            0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
            0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
        };
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
                   (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
                   static_cast<std::uint32_t>(block[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
        std::uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = h + S1 + ch + kK[i] + w[i];
            const std::uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = S0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        state_[0] += a;
        state_[1] += b;
        state_[2] += c;
        state_[3] += d;
        state_[4] += e;
        state_[5] += f;
        state_[6] += g;
        state_[7] += h;
    }

    std::uint32_t state_[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    std::uint8_t buf_[64] = {};
    std::size_t buf_len_ = 0;
    std::uint64_t total_bits_ = 0;
};

std::int64_t quantize_nm(double um) {
    return static_cast<std::int64_t>(std::llround(um * 1000.0));
}

std::uint32_t clamp_chunk_limit(std::uint32_t requested) {
    if (requested == 0u) return 1u;
    return std::min(requested, kGpu2MaxCandidatesPerChunk);
}

template <class Fn>
std::vector<BgaChunkTelemetry> run_chunked_parallel(std::size_t total, int threads,
                                                    std::uint32_t max_chunk_req, Fn&& fn) {
    std::vector<BgaChunkTelemetry> telemetry;
    if (total == 0) return telemetry;
    const std::uint32_t chunk_cap = clamp_chunk_limit(max_chunk_req);
    const int n_threads = std::max(1, threads);
    std::uint32_t chunk_idx = 0;
    for (std::size_t off = 0; off < total; off += chunk_cap) {
        const std::size_t cnt = std::min<std::size_t>(chunk_cap, total - off);
        const auto t0 = std::chrono::steady_clock::now();
        if (n_threads <= 1 || cnt < 64) {
            fn(off, off + cnt);
        } else {
            const int workers = std::min<int>(n_threads, static_cast<int>(cnt));
            std::vector<std::thread> pool;
            pool.reserve(static_cast<std::size_t>(workers - 1));
            const std::size_t base = cnt / static_cast<std::size_t>(workers);
            const std::size_t rem = cnt % static_cast<std::size_t>(workers);
            std::size_t cur = off;
            std::size_t main_begin = off;
            std::size_t main_end = off;
            for (int w = 0; w < workers; ++w) {
                const std::size_t len = base + (static_cast<std::size_t>(w) < rem ? 1u : 0u);
                const std::size_t b = cur;
                const std::size_t e = cur + len;
                cur = e;
                if (w == 0) {
                    main_begin = b;
                    main_end = e;
                } else {
                    pool.emplace_back([&, b, e]() { fn(b, e); });
                }
            }
            fn(main_begin, main_end);
            for (auto& th : pool) th.join();
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        telemetry.push_back({chunk_idx++, off, cnt, ms});
    }
    return telemetry;
}

double polyline_length_um(const std::vector<Vec2>& pts) {
    double total = 0.0;
    for (std::size_t i = 0; i + 1 < pts.size(); ++i) total += norm(pts[i + 1] - pts[i]);
    return total;
}

double side_axis_coord(Vec2 p, BgaExitSide side) {
    return (side == BgaExitSide::East || side == BgaExitSide::West) ? p.y : p.x;
}

std::pair<double, double> dir_unit_offset(BgaEscapeDir dir) {
    switch (dir) {
        case BgaEscapeDir::N:  return {0.0, 1.0};
        case BgaEscapeDir::NE: return {1.0, 1.0};
        case BgaEscapeDir::E:  return {1.0, 0.0};
        case BgaEscapeDir::SE: return {1.0, -1.0};
        case BgaEscapeDir::S:  return {0.0, -1.0};
        case BgaEscapeDir::SW: return {-1.0, -1.0};
        case BgaEscapeDir::W:  return {-1.0, 0.0};
        case BgaEscapeDir::NW: return {-1.0, 1.0};
    }
    return {1.0, 1.0};
}

double resolve_track_width(const Board& board, const BgaArraySpec& bga, int net_idx, int layer) {
    if (layer >= 0 && static_cast<std::size_t>(layer) < bga.layer_track_width_um.size() &&
        bga.layer_track_width_um[static_cast<std::size_t>(layer)] > 0.0) {
        return bga.layer_track_width_um[static_cast<std::size_t>(layer)];
    }
    if (net_idx >= 0 && static_cast<std::size_t>(net_idx) < board.nets.size() &&
        board.nets[static_cast<std::size_t>(net_idx)].width > 0.0) {
        return board.nets[static_cast<std::size_t>(net_idx)].width;
    }
    if (bga.default_track_width_um > 0.0) return bga.default_track_width_um;
    return board.default_width > 0.0 ? board.default_width : 100.0;
}

double resolve_clearance(const Board& board, const BgaArraySpec& bga, int net_idx, int layer) {
    if (layer >= 0 && static_cast<std::size_t>(layer) < bga.layer_clearance_um.size() &&
        bga.layer_clearance_um[static_cast<std::size_t>(layer)] > 0.0) {
        return bga.layer_clearance_um[static_cast<std::size_t>(layer)];
    }
    if (net_idx >= 0 && static_cast<std::size_t>(net_idx) < board.nets.size() &&
        board.nets[static_cast<std::size_t>(net_idx)].clearance > 0.0) {
        return board.nets[static_cast<std::size_t>(net_idx)].clearance;
    }
    if (bga.default_clearance_um > 0.0) return bga.default_clearance_um;
    return board.default_clearance > 0.0 ? board.default_clearance : 100.0;
}

int resolve_via_padstack(const Board& board, const BgaArraySpec& bga, int net_idx) {
    if (bga.via_padstack >= 0 && static_cast<std::size_t>(bga.via_padstack) < board.vias.size()) {
        return bga.via_padstack;
    }
    if (net_idx >= 0 && static_cast<std::size_t>(net_idx) < board.nets.size()) {
        const int nv = board.nets[static_cast<std::size_t>(net_idx)].via;
        if (nv >= 0 && static_cast<std::size_t>(nv) < board.vias.size()) return nv;
    }
    return board.vias.empty() ? -1 : 0;
}

int make_channel_id(int bga_idx, int layer, BgaExitSide side, int slot) {
    const std::uint32_t h =
        (static_cast<std::uint32_t>(bga_idx) * 2654435761u) ^
        (static_cast<std::uint32_t>(layer + 17) * 2246822519u) ^
        (static_cast<std::uint32_t>(static_cast<int>(side) + 3) * 3266489917u) ^
        (static_cast<std::uint32_t>(slot + 4096) * 668265263u);
    return static_cast<int>(h & 0x7FFFFFFFu);
}

// Compute exact integer FNV-1a 64-bit hash from a SHA-256 hex string (first 16 hex digits).
std::uint64_t hash64_from_sha256_hex(const std::string& hex) {
    std::uint64_t h = 0;
    const std::size_t n = std::min<std::size_t>(hex.size(), 16u);
    for (std::size_t i = 0; i < n; ++i) {
        const char ch = hex[i];
        std::uint64_t nibble = 0;
        if (ch >= '0' && ch <= '9') nibble = static_cast<std::uint64_t>(ch - '0');
        else if (ch >= 'a' && ch <= 'f') nibble = static_cast<std::uint64_t>(10 + (ch - 'a'));
        h = (h << 4) | nibble;
    }
    return h;
}

// Lightweight 2D spatial hash index for O(1)-amortized pairwise conflict checks of committed
// escape copper during CPU-authoritative selection.
struct CommittedCopperPiece {
    int net = -1;
    LayerSpan span;
    bool via = false;
    Shape shape;
    Box bbox;
    double drill = 0.0;
    double copper_clearance = 0.0;
};

class CommittedGrid {
public:
    explicit CommittedGrid(double cell_um) : cell_um_(std::max(250.0, cell_um)) {}

    void add(const CommittedCopperPiece& piece) {
        const int idx = static_cast<int>(items_.size());
        items_.push_back(piece);
        const int x0 = cell(piece.bbox.x0);
        const int x1 = cell(piece.bbox.x1);
        const int y0 = cell(piece.bbox.y0);
        const int y1 = cell(piece.bbox.y1);
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                buckets_[pack(x, y)].push_back(idx);
            }
        }
    }

    bool conflicts(const CommittedCopperPiece& cand, const RouterOptions& opt_m, double max_reach) const {
        constexpr double kSafetyEps = 0.01;  // 10 nm above verify_routes' 1 nm tolerance
        const Box q = cand.bbox.inflated(max_reach + kSafetyEps);
        const int x0 = cell(q.x0);
        const int x1 = cell(q.x1);
        const int y0 = cell(q.y0);
        const int y1 = cell(q.y1);

        if (seen_.size() < items_.size()) seen_.resize(items_.size(), 0u);
        if (++stamp_ == 0u) {
            std::fill(seen_.begin(), seen_.end(), 0u);
            stamp_ = 1u;
        }

        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const auto it = buckets_.find(pack(x, y));
                if (it == buckets_.end()) continue;
                for (int idx : it->second) {
                    if (seen_[static_cast<std::size_t>(idx)] == stamp_) continue;
                    seen_[static_cast<std::size_t>(idx)] = stamp_;
                    const CommittedCopperPiece& o = items_[static_cast<std::size_t>(idx)];
                    if (!spans_overlap(cand.span, o.span)) continue;
                    if (o.bbox.x1 < q.x0 || o.bbox.x0 > q.x1 || o.bbox.y1 < q.y0 || o.bbox.y0 > q.y1) continue;

                    if (cand.via && o.via && cand.drill > 0.0 && o.drill > 0.0) {
                        if (norm(cand.shape.a - o.shape.a) <
                            (cand.drill + o.drill) * 0.5 + opt_m.hole_to_hole_um + kSafetyEps) {
                            return true;
                        }
                    }
                    if (cand.net == o.net && cand.net >= 0) {
                        if (cand.via && o.via &&
                            norm(cand.shape.a - o.shape.a) < cand.shape.r + o.shape.r + kSafetyEps) {
                            return true;
                        }
                        continue;
                    }
                    if (cand.via && cand.drill > 0.0 &&
                        dist_point_shape(cand.shape.a, o.shape) <
                            cand.drill * 0.5 + opt_m.hole_clearance_um + kSafetyEps) {
                        return true;
                    }
                    if (o.via && o.drill > 0.0 &&
                        dist_point_shape(o.shape.a, cand.shape) <
                            o.drill * 0.5 + opt_m.hole_clearance_um + kSafetyEps) {
                        return true;
                    }
                    const double need = std::max(cand.copper_clearance, o.copper_clearance);
                    const double d = dist_shape_shape(cand.shape, o.shape);
                    if (d < need + kSafetyEps || d <= kZeroGap) return true;
                }
            }
        }
        return false;
    }

private:
    int cell(double v) const { return static_cast<int>(std::floor(v / cell_um_)); }
    static std::uint64_t pack(int x, int y) {
        return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(x)) << 32) |
               static_cast<std::uint64_t>(static_cast<std::uint32_t>(y));
    }

    double cell_um_ = 1000.0;
    std::vector<CommittedCopperPiece> items_;
    std::unordered_map<std::uint64_t, std::vector<int>> buckets_;
    mutable std::vector<std::uint32_t> seen_;
    mutable std::uint32_t stamp_ = 0u;
};

void build_candidate_pieces(const Board& board, const BgaArraySpec& bga, const BgaEscapeCandidate& cand,
                            const RouterOptions& opt_m, std::vector<CommittedCopperPiece>& out) {
    out.clear();
    const int nl = static_cast<int>(board.layers.size());
    const double rc = detail::routed_clearance(board, cand.net_index, opt_m);
    for (std::size_t i = 0; i + 1 < cand.dogbone_pts.size(); ++i) {
        const Shape s = Shape::capsule(cand.dogbone_pts[i], cand.dogbone_pts[i + 1], cand.track_width_um * 0.5);
        out.push_back({cand.net_index, LayerSpan{bga.pad_layer, bga.pad_layer}, false, s, s.bbox(), 0.0, rc});
    }
    if (cand.uses_via) {
        double dia = bga.via_diameter_um;
        double drill = bga.via_drill_um;
        LayerSpan vspan{0, std::max(0, nl - 1)};
        if (cand.via_padstack >= 0 && static_cast<std::size_t>(cand.via_padstack) < board.vias.size()) {
            const ViaPadstack& vp = board.vias[static_cast<std::size_t>(cand.via_padstack)];
            if (vp.diameter > 0.0) dia = vp.diameter;
            if (vp.drill > 0.0) drill = vp.drill;
            const LayerSpan resolved = effective_via_span(board, vp);
            if (resolved.valid(nl)) vspan = resolved;
        }
        const Shape s = Shape::circle(cand.via_pos, dia * 0.5);
        out.push_back({cand.net_index, vspan, true, s, s.bbox(), drill, rc});
    }
    for (std::size_t i = 0; i + 1 < cand.escape_pts.size(); ++i) {
        const Shape s = Shape::capsule(cand.escape_pts[i], cand.escape_pts[i + 1], cand.track_width_um * 0.5);
        out.push_back({cand.net_index, LayerSpan{cand.escape_layer, cand.escape_layer}, false, s, s.bbox(), 0.0, rc});
    }
}

bool static_check_candidate(const Board& board, const BgaArraySpec& bga, const BgaEscapeCandidate& cand,
                            const detail::StaticChecker& checker,
                            const std::vector<CommittedCopperPiece>& pieces) {
    const int nl = static_cast<int>(board.layers.size());
    if (cand.escape_layer < 0 || cand.escape_layer >= nl) return false;
    if (cand.uses_via && (cand.via_padstack < 0 || static_cast<std::size_t>(cand.via_padstack) >= board.vias.size())) {
        return false;
    }
    if (cand.escape_pts.size() < 2) return false;
    if (cand.track_width_um <= 0.0) return false;
    if (cand.uses_via) {
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(cand.via_padstack)];
        const LayerSpan vspan = effective_via_span(board, vp);
        if (!via_touches_layer(vspan, bga.pad_layer) || !via_touches_layer(vspan, cand.escape_layer)) {
            return false;
        }
    }
    for (const auto& p : pieces) {
        const int layer_arg = p.via ? -1 : p.span.from;
        if (!checker.clear(p.net, layer_arg, p.via, p.shape, p.drill)) return false;
    }
    return true;
}

// Compute tile box [tx0..tx1] x [ty0..ty1] spanned by a net's bounding box in GAP-LA.
void net_tile_range(const LayerAssignProblem& prob, const Box& bb, int& tx0, int& ty0, int& tx1, int& ty1) {
    const double bw = std::max(1.0, prob.board_bbox_um.x1 - prob.board_bbox_um.x0);
    const double bh = std::max(1.0, prob.board_bbox_um.y1 - prob.board_bbox_um.y0);
    auto clamp_x = [&](double x) {
        const double f = (x - prob.board_bbox_um.x0) / bw;
        const int t = static_cast<int>(std::floor(f * prob.tile_nx));
        return std::clamp(t, 0, prob.tile_nx - 1);
    };
    auto clamp_y = [&](double y) {
        const double f = (y - prob.board_bbox_um.y0) / bh;
        const int t = static_cast<int>(std::floor(f * prob.tile_ny));
        return std::clamp(t, 0, prob.tile_ny - 1);
    };
    if (bb.empty()) {
        tx0 = tx1 = 0;
        ty0 = ty1 = 0;
        return;
    }
    tx0 = clamp_x(bb.x0);
    tx1 = clamp_x(bb.x1);
    ty0 = clamp_y(bb.y0);
    ty1 = clamp_y(bb.y1);
    if (tx0 > tx1) std::swap(tx0, tx1);
    if (ty0 > ty1) std::swap(ty0, ty1);
}

bool layer_legal_for_net(const LayerAssignProblem& prob, const LayerAssignNet& net, int li) {
    if (li < 0 || static_cast<std::size_t>(li) >= prob.layers.size()) return false;
    const LayerAssignLayerSpec& ls = prob.layers[static_cast<std::size_t>(li)];
    if (ls.is_plane) return false;
    if (net.fixed_layer >= 0 && ls.layer_index != net.fixed_layer) return false;
    if (ls.layer_index >= 0 && ls.layer_index < 64) {
        const std::uint64_t bit = std::uint64_t{1} << static_cast<unsigned>(ls.layer_index);
        if ((net.allowed_layer_mask & bit) == 0u) return false;
    }
    return true;
}

int compute_ref_plane_distance(const LayerAssignNet& net, const LayerAssignLayerSpec& ls) {
    if (!net.preferred_ref_layers.empty()) {
        int best = std::numeric_limits<int>::max();
        for (int rl : net.preferred_ref_layers) {
            best = std::min(best, std::abs(ls.layer_index - rl));
        }
        return best;
    }
    return std::max(0, ls.reference_plane_distance);
}

std::vector<bool> make_plane_mask(int copper_layers, bool include_reference_planes) {
    std::vector<bool> is_plane(static_cast<std::size_t>(copper_layers), false);
    if (!include_reference_planes || copper_layers < 4) return is_plane;
    if (copper_layers == 4) {
        is_plane[1] = true;
        is_plane[2] = true;
    } else if (copper_layers == 6) {
        is_plane[1] = true;
        is_plane[4] = true;
    } else if (copper_layers == 8) {
        is_plane[2] = true;
        is_plane[5] = true;
    } else if (copper_layers == 16) {
        is_plane[1] = true;
        is_plane[4] = true;
        is_plane[7] = true;
        is_plane[8] = true;
        is_plane[11] = true;
        is_plane[14] = true;
    } else {
        for (int l = 1; l + 1 < copper_layers; ++l) {
            if (l % 3 == 1) is_plane[static_cast<std::size_t>(l)] = true;
        }
    }
    return is_plane;
}

}  // namespace

// ---------------------------------------------------------------------------
// SoA byte footprint helpers
// ---------------------------------------------------------------------------

std::size_t BgaCandidateBatch::soa_bytes() const {
    return bga_idx.size() * sizeof(std::int32_t) +
           ball_idx.size() * sizeof(std::int32_t) +
           candidate_idx.size() * sizeof(std::int32_t) +
           escape_layer.size() * sizeof(std::int32_t) +
           exit_side.size() * sizeof(std::uint8_t) +
           dogbone_dir.size() * sizeof(std::uint8_t) +
           non_primary_dogbone.size() * sizeof(std::uint8_t) +
           boundary_exit_slot.size() * sizeof(std::int32_t) +
           channel_id.size() * sizeof(std::int32_t) +
           channel_demand.size() * sizeof(std::int32_t) +
           length_nm.size() * sizeof(std::int64_t) +
           via_count.size() * sizeof(std::int32_t) +
           via_span_layers.size() * sizeof(std::int32_t) +
           crossing_inversions.size() * sizeof(std::int32_t) +
           target_misalign_nm.size() * sizeof(std::int64_t) +
           ring_layer_mismatch.size() * sizeof(std::int32_t) +
           scores.size() * sizeof(std::int64_t);
}

std::size_t LayerAssignBatch::soa_bytes() const {
    return net_idx.size() * sizeof(std::int32_t) +
           layer_idx.size() * sizeof(std::int32_t) +
           tile_overflow_delta.size() * sizeof(std::int32_t) +
           via_span_cost.size() * sizeof(std::int32_t) +
           non_pref_dir_penalty.size() * sizeof(std::int32_t) +
           ref_plane_dist_penalty.size() * sizeof(std::int32_t) +
           bus_mismatch_penalty.size() * sizeof(std::int32_t) +
           legal.size() * sizeof(std::uint8_t) +
           scores.size() * sizeof(std::int64_t);
}

// ---------------------------------------------------------------------------
// Part 1: BGA Array Detection, Candidate Enumeration, Scoring & Certification
// ---------------------------------------------------------------------------

std::vector<BgaArraySpec> detect_bga_arrays(const Board& board, const RouterOptions& opt,
                                            int min_rows, int min_cols) {
    (void)opt;
    std::vector<BgaArraySpec> out;
    if (board.layers.empty() || min_rows < 2 || min_cols < 2) return out;

    std::map<std::string, std::vector<int>> by_ref;
    for (std::size_t pi = 0; pi < board.pads.size(); ++pi) {
        if (!board.pads[pi].ref.empty()) by_ref[board.pads[pi].ref].push_back(static_cast<int>(pi));
    }

    auto cluster_coords = [](std::vector<double> vals, double tol) {
        std::sort(vals.begin(), vals.end());
        std::vector<double> centers;
        for (double v : vals) {
            if (centers.empty() || std::abs(v - centers.back()) > tol) {
                centers.push_back(v);
            }
        }
        return centers;
    };

    std::vector<int> signal_layers;
    for (std::size_t l = 0; l < board.layers.size(); ++l) {
        if (!board.layers[l].power) signal_layers.push_back(static_cast<int>(l));
    }
    if (signal_layers.empty()) {
        for (std::size_t l = 0; l < board.layers.size(); ++l) signal_layers.push_back(static_cast<int>(l));
    }

    for (const auto& [ref, pad_indices] : by_ref) {
        if (static_cast<int>(pad_indices.size()) < (min_rows * min_cols) / 2) continue;
        int pad_layer = -2;
        bool valid_smd = true;
        std::vector<double> xs, ys;
        xs.reserve(pad_indices.size());
        ys.reserve(pad_indices.size());
        double pad_dia_sum = 0.0;
        int pad_dia_cnt = 0;
        for (int pi : pad_indices) {
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            if (pad.copper.empty()) {
                valid_smd = false;
                break;
            }
            for (const auto& cs : pad.copper) {
                if (cs.layer < 0) {
                    valid_smd = false;
                    break;
                }
                if (pad_layer == -2) pad_layer = cs.layer;
                else if (pad_layer != cs.layer) {
                    valid_smd = false;
                    break;
                }
                const Box bb = cs.shape.bbox();
                pad_dia_sum += 0.5 * ((bb.x1 - bb.x0) + (bb.y1 - bb.y0));
                ++pad_dia_cnt;
            }
            if (!valid_smd) break;
            xs.push_back(pad.pos.x);
            ys.push_back(pad.pos.y);
        }
        if (!valid_smd || pad_layer < 0) continue;

        const std::vector<double> ux = cluster_coords(xs, 1.0);
        const std::vector<double> uy = cluster_coords(ys, 1.0);
        const int cols = static_cast<int>(ux.size());
        const int rows = static_cast<int>(uy.size());
        if (rows < min_rows || cols < min_cols) continue;

        // Verify regular grid pitch and solid interior occupancy (excludes hollow QFP perimeters).
        std::vector<double> dxs, dys;
        for (int c = 0; c + 1 < cols; ++c) dxs.push_back(ux[static_cast<std::size_t>(c + 1)] - ux[static_cast<std::size_t>(c)]);
        for (int r = 0; r + 1 < rows; ++r) dys.push_back(uy[static_cast<std::size_t>(r + 1)] - uy[static_cast<std::size_t>(r)]);
        std::sort(dxs.begin(), dxs.end());
        std::sort(dys.begin(), dys.end());
        const double px = dxs[dxs.size() / 2];
        const double py = dys[dys.size() / 2];
        if (px <= 10.0 || py <= 10.0) continue;
        const double pitch = 0.5 * (px + py);
        if (std::abs(px - py) > 0.05 * pitch) continue;
        bool regular = true;
        for (double d : dxs) {
            if (std::abs(d - pitch) > 0.05 * pitch) {
                regular = false;
                break;
            }
        }
        for (double d : dys) {
            if (std::abs(d - pitch) > 0.05 * pitch) {
                regular = false;
                break;
            }
        }
        if (!regular) continue;

        // Require at least 50% grid fill so hollow 4-sided perimeter packages are skipped.
        if (static_cast<double>(pad_indices.size()) < 0.5 * static_cast<double>(rows * cols)) continue;

        BgaArraySpec spec;
        spec.ref = ref;
        spec.rows = rows;
        spec.cols = cols;
        spec.pitch_nm = quantize_nm(pitch);
        spec.pad_diameter_um = pad_dia_cnt > 0 ? pad_dia_sum / static_cast<double>(pad_dia_cnt) : pitch * 0.4;
        spec.origin_um = {ux.front(), uy.front()};
        spec.bbox_um = {ux.front(), uy.front(), ux.back(), uy.back()};
        spec.pad_layer = pad_layer;
        spec.routing_layers = signal_layers;
        if (std::find(spec.routing_layers.begin(), spec.routing_layers.end(), pad_layer) == spec.routing_layers.end()) {
            spec.routing_layers.insert(spec.routing_layers.begin(), pad_layer);
        }
        spec.default_track_width_um = board.default_width > 0.0 ? board.default_width : 100.0;
        spec.default_clearance_um = board.default_clearance > 0.0 ? board.default_clearance : 100.0;
        if (!board.vias.empty()) {
            spec.via_padstack = 0;
            spec.via_diameter_um = board.vias[0].diameter;
            spec.via_drill_um = board.vias[0].drill;
        }

        spec.balls.reserve(pad_indices.size());
        for (int pi : pad_indices) {
            const Pad& pad = board.pads[static_cast<std::size_t>(pi)];
            const int col = static_cast<int>(
                std::clamp<std::int64_t>(std::llround((pad.pos.x - ux.front()) / pitch), 0, cols - 1));
            const int row = static_cast<int>(
                std::clamp<std::int64_t>(std::llround((pad.pos.y - uy.front()) / pitch), 0, rows - 1));
            BgaBallSpec ball;
            ball.pad_index = pi;
            ball.net_index = pad.net;
            ball.row = row;
            ball.col = col;
            ball.ring = std::min({row, rows - 1 - row, col, cols - 1 - col});
            ball.pos = pad.pos;
            if (pad.net >= 0 && static_cast<std::size_t>(pad.net) < board.nets.size()) {
                Vec2 sum{0.0, 0.0};
                int other_cnt = 0;
                for (int op : board.nets[static_cast<std::size_t>(pad.net)].pads) {
                    if (op == pi || op < 0 || static_cast<std::size_t>(op) >= board.pads.size()) continue;
                    sum = sum + board.pads[static_cast<std::size_t>(op)].pos;
                    ++other_cnt;
                }
                if (other_cnt > 0) {
                    ball.has_target_centroid = true;
                    ball.target_centroid = sum * (1.0 / static_cast<double>(other_cnt));
                }
            }
            spec.balls.push_back(ball);
        }
        std::sort(spec.balls.begin(), spec.balls.end(), [](const BgaBallSpec& a, const BgaBallSpec& b) {
            return std::tie(a.ring, a.row, a.col, a.pad_index) < std::tie(b.ring, b.row, b.col, b.pad_index);
        });
        out.push_back(std::move(spec));
    }
    return out;
}

void enumerate_bga_escape_candidates(const Board& board, const std::vector<BgaArraySpec>& bgas,
                                     const RouterOptions& router_opt, const BgaEscapeOptions& escape_opt,
                                     std::vector<BgaEscapeCandidate>& out_candidates,
                                     BgaCandidateBatch& out_batch) {
    out_candidates.clear();
    out_batch = BgaCandidateBatch{};
    if (board.layers.empty() || bgas.empty()) return;

    const RouterOptions opt_m = detail::with_margin(router_opt);
    const int nl = static_cast<int>(board.layers.size());
    const double exit_margin = std::max(50.0, escape_opt.exit_margin_um);

    std::unordered_map<int, int> channel_ball_demand;

    for (std::size_t bi = 0; bi < bgas.size(); ++bi) {
        const BgaArraySpec& bga = bgas[bi];
        if (bga.pitch_nm <= 0 || bga.rows <= 0 || bga.cols <= 0) continue;
        const double pitch = static_cast<double>(bga.pitch_nm) / 1000.0;

        // Build ordered unique routing layers list with pad_layer first if present.
        std::vector<int> layers;
        for (int l : bga.routing_layers) {
            if (l >= 0 && l < nl && std::find(layers.begin(), layers.end(), l) == layers.end()) {
                layers.push_back(l);
            }
        }
        if (layers.empty()) {
            for (int l = 0; l < nl; ++l) {
                if (!board.layers[static_cast<std::size_t>(l)].power) layers.push_back(l);
            }
            if (layers.empty()) layers.push_back(0);
        }
        const auto pad_layer_it = std::find(layers.begin(), layers.end(), bga.pad_layer);
        if (pad_layer_it != layers.end() && pad_layer_it != layers.begin()) {
            std::rotate(layers.begin(), pad_layer_it, pad_layer_it + 1);
        }
        const bool has_pad_layer = (!layers.empty() && layers[0] == bga.pad_layer);
        const int inner_count = std::max(0, static_cast<int>(layers.size()) - (has_pad_layer ? 1 : 0));

        // Build per-bus peer lookup for crossing inversion evaluation.
        std::unordered_map<int, std::vector<int>> bus_peers;
        for (std::size_t k = 0; k < bga.balls.size(); ++k) {
            if (bga.balls[k].bus_group_id >= 0 && bga.balls[k].has_target_centroid) {
                bus_peers[bga.balls[k].bus_group_id].push_back(static_cast<int>(k));
            }
        }

        const double exit_north_y = bga.bbox_um.y1 + pitch * 0.5 + exit_margin;
        const double exit_south_y = bga.bbox_um.y0 - pitch * 0.5 - exit_margin;
        const double exit_east_x = bga.bbox_um.x1 + pitch * 0.5 + exit_margin;
        const double exit_west_x = bga.bbox_um.x0 - pitch * 0.5 - exit_margin;

        for (std::size_t ki = 0; ki < bga.balls.size(); ++ki) {
            const BgaBallSpec& ball = bga.balls[ki];
            int cand_ord = 0;
            const int via_ps = resolve_via_padstack(board, bga, ball.net_index);
            double via_dia = bga.via_diameter_um;
            double via_drill = bga.via_drill_um;
            int via_span_layers = std::max(0, nl - 1);
            if (via_ps >= 0 && static_cast<std::size_t>(via_ps) < board.vias.size()) {
                const ViaPadstack& vp = board.vias[static_cast<std::size_t>(via_ps)];
                if (vp.diameter > 0.0) via_dia = vp.diameter;
                if (vp.drill > 0.0) via_drill = vp.drill;
                const LayerSpan vspan = effective_via_span(board, vp);
                if (vspan.valid(nl)) via_span_layers = vspan.layer_step();
            }

            const bool north_half = ball.row >= bga.rows / 2;
            const bool east_half = ball.col >= bga.cols / 2;
            const BgaEscapeDir primary_diag =
                north_half ? (east_half ? BgaEscapeDir::NE : BgaEscapeDir::NW)
                           : (east_half ? BgaEscapeDir::SE : BgaEscapeDir::SW);

            auto target_faces_side = [](const BgaBallSpec& b, BgaExitSide side) -> bool {
                const Vec2 d = b.target_centroid - b.pos;
                if (side == BgaExitSide::East) return d.x >= std::abs(d.y) - 1.0 && d.x > 1.0;
                if (side == BgaExitSide::West) return -d.x >= std::abs(d.y) - 1.0 && d.x < -1.0;
                if (side == BgaExitSide::North) return d.y >= std::abs(d.x) - 1.0 && d.y > 1.0;
                return -d.y >= std::abs(d.x) - 1.0 && d.y < -1.0;
            };

            auto compute_inversions = [&](BgaExitSide side, Vec2 exit_pt) -> int {
                if (ball.bus_group_id < 0 || !ball.has_target_centroid) return 0;
                if (!target_faces_side(ball, side)) return 0;
                const auto it = bus_peers.find(ball.bus_group_id);
                if (it == bus_peers.end()) return 0;
                int inv = 0;
                const double my_t = side_axis_coord(ball.target_centroid, side);
                const double my_e = side_axis_coord(exit_pt, side);
                for (int pj : it->second) {
                    if (pj == static_cast<int>(ki)) continue;
                    const BgaBallSpec& peer = bga.balls[static_cast<std::size_t>(pj)];
                    if (!target_faces_side(peer, side)) continue;
                    const double peer_t = side_axis_coord(peer.target_centroid, side);
                    const double peer_e = side_axis_coord(peer.pos, side);
                    const double dt = my_t - peer_t;
                    const double de = my_e - peer_e;
                    if ((dt > 1.0 && de < -1.0) || (dt < -1.0 && de > 1.0)) ++inv;
                }
                return inv;
            };

            auto push_candidate = [&](BgaEscapeCandidate c, int preferred_rank, int actual_rank,
                                      bool non_primary_db, bool is_primary_channel) {
                c.bga_idx = static_cast<int>(bi);
                c.ball_idx = static_cast<int>(ki);
                c.candidate_idx = cand_ord++;
                c.pad_index = ball.pad_index;
                c.net_index = ball.net_index;
                const double len_um = polyline_length_um(c.dogbone_pts) + polyline_length_um(c.escape_pts);
                c.length_nm = quantize_nm(len_um);
                c.via_count = c.uses_via ? 1 : 0;
                c.via_span_layers = c.uses_via ? via_span_layers : 0;
                const double origin_axis = (c.exit_side == BgaExitSide::East || c.exit_side == BgaExitSide::West)
                                               ? bga.origin_um.y
                                               : bga.origin_um.x;
                const double exit_axis = side_axis_coord(c.exit_point, c.exit_side);
                c.boundary_exit_slot =
                    static_cast<int>(std::llround((exit_axis - origin_axis) / (pitch * 0.25)));
                const int base_slot = static_cast<int>(std::llround((exit_axis - origin_axis) / pitch));
                c.channel_id = make_channel_id(c.bga_idx, c.escape_layer, c.exit_side, base_slot);
                c.crossing_inversions = compute_inversions(c.exit_side, c.exit_point);
                const std::int64_t misalign_nm =
                    ball.has_target_centroid ? quantize_nm(norm(c.exit_point - ball.target_centroid)) : 0;
                const int mismatch = std::abs(actual_rank - preferred_rank);

                out_batch.bga_idx.push_back(c.bga_idx);
                out_batch.ball_idx.push_back(c.ball_idx);
                out_batch.candidate_idx.push_back(c.candidate_idx);
                out_batch.escape_layer.push_back(c.escape_layer);
                out_batch.exit_side.push_back(static_cast<std::uint8_t>(c.exit_side));
                out_batch.dogbone_dir.push_back(static_cast<std::uint8_t>(c.dogbone_dir));
                out_batch.non_primary_dogbone.push_back(non_primary_db ? 1u : 0u);
                out_batch.boundary_exit_slot.push_back(c.boundary_exit_slot);
                out_batch.channel_id.push_back(c.channel_id);
                out_batch.channel_demand.push_back(0);  // populated after enumeration pass
                out_batch.length_nm.push_back(c.length_nm);
                out_batch.via_count.push_back(c.via_count);
                out_batch.via_span_layers.push_back(c.via_span_layers);
                out_batch.crossing_inversions.push_back(c.crossing_inversions);
                out_batch.target_misalign_nm.push_back(misalign_nm);
                out_batch.ring_layer_mismatch.push_back(mismatch);
                out_batch.scores.push_back(0);
                if (is_primary_channel) ++channel_ball_demand[c.channel_id];
                out_candidates.push_back(std::move(c));
            };

            const int preferred_rank =
                (ball.ring == 0 && has_pad_layer)
                    ? 0
                    : (inner_count > 0 ? (has_pad_layer ? 1 : 0) + ((std::max(0, ball.ring - (has_pad_layer ? 1 : 0))) % inner_count)
                                       : 0);

            // 1. Direct surface escape candidates on pad_layer (0 vias) for outer-ring balls.
            if (has_pad_layer && ball.ring == 0) {
                const double tw = resolve_track_width(board, bga, ball.net_index, bga.pad_layer);
                const double cl = resolve_clearance(board, bga, ball.net_index, bga.pad_layer);
                const double outer_step = pitch * 0.5;
                auto emit_surface = [&](BgaExitSide side, BgaEscapeDir dir, Vec2 exit_pt,
                                        const std::vector<Vec2>& pts, bool primary_ch) {
                    BgaEscapeCandidate c;
                    c.escape_layer = bga.pad_layer;
                    c.exit_side = side;
                    c.dogbone_dir = dir;
                    c.uses_via = false;
                    c.via_in_pad = false;
                    c.via_padstack = -1;
                    c.track_width_um = tw;
                    c.clearance_um = cl;
                    c.escape_pts = pts;
                    c.exit_point = exit_pt;
                    push_candidate(std::move(c), preferred_rank, 0, false, primary_ch);
                };
                if (ball.row == bga.rows - 1 && bga.exit_sides[static_cast<std::size_t>(BgaExitSide::North)]) {
                    const Vec2 p1{ball.pos.x, exit_north_y};
                    emit_surface(BgaExitSide::North, BgaEscapeDir::N, p1, {ball.pos, p1}, true);
                    // Outer-boundary 45-degree slot shifts for ordered bus alignment.
                    for (int s : {-1, 1}) {
                        const double shift = static_cast<double>(s) * pitch;
                        const double y_mid = bga.bbox_um.y1 + outer_step;
                        const double y_bend = y_mid + std::abs(shift);
                        const double y_fin = std::max(exit_north_y, y_bend + 50.0);
                        const Vec2 p_exit{ball.pos.x + shift, y_fin};
                        emit_surface(BgaExitSide::North, s > 0 ? BgaEscapeDir::NE : BgaEscapeDir::NW, p_exit,
                                     {ball.pos, {ball.pos.x, y_mid}, {ball.pos.x + shift, y_bend}, p_exit}, false);
                    }
                }
                if (ball.row == 0 && bga.exit_sides[static_cast<std::size_t>(BgaExitSide::South)]) {
                    const Vec2 p1{ball.pos.x, exit_south_y};
                    emit_surface(BgaExitSide::South, BgaEscapeDir::S, p1, {ball.pos, p1}, true);
                    for (int s : {-1, 1}) {
                        const double shift = static_cast<double>(s) * pitch;
                        const double y_mid = bga.bbox_um.y0 - outer_step;
                        const double y_bend = y_mid - std::abs(shift);
                        const double y_fin = std::min(exit_south_y, y_bend - 50.0);
                        const Vec2 p_exit{ball.pos.x + shift, y_fin};
                        emit_surface(BgaExitSide::South, s > 0 ? BgaEscapeDir::SE : BgaEscapeDir::SW, p_exit,
                                     {ball.pos, {ball.pos.x, y_mid}, {ball.pos.x + shift, y_bend}, p_exit}, false);
                    }
                }
                if (ball.col == bga.cols - 1 && bga.exit_sides[static_cast<std::size_t>(BgaExitSide::East)]) {
                    const Vec2 p1{exit_east_x, ball.pos.y};
                    emit_surface(BgaExitSide::East, BgaEscapeDir::E, p1, {ball.pos, p1}, true);
                    for (int s : {-1, 1}) {
                        const double shift = static_cast<double>(s) * pitch;
                        const double x_mid = bga.bbox_um.x1 + outer_step;
                        const double x_bend = x_mid + std::abs(shift);
                        const double x_fin = std::max(exit_east_x, x_bend + 50.0);
                        const Vec2 p_exit{x_fin, ball.pos.y + shift};
                        emit_surface(BgaExitSide::East, s > 0 ? BgaEscapeDir::NE : BgaEscapeDir::SE, p_exit,
                                     {ball.pos, {x_mid, ball.pos.y}, {x_bend, ball.pos.y + shift}, p_exit}, false);
                    }
                }
                if (ball.col == 0 && bga.exit_sides[static_cast<std::size_t>(BgaExitSide::West)]) {
                    const Vec2 p1{exit_west_x, ball.pos.y};
                    emit_surface(BgaExitSide::West, BgaEscapeDir::W, p1, {ball.pos, p1}, true);
                    for (int s : {-1, 1}) {
                        const double shift = static_cast<double>(s) * pitch;
                        const double x_mid = bga.bbox_um.x0 - outer_step;
                        const double x_bend = x_mid - std::abs(shift);
                        const double x_fin = std::min(exit_west_x, x_bend - 50.0);
                        const Vec2 p_exit{x_fin, ball.pos.y + shift};
                        emit_surface(BgaExitSide::West, s > 0 ? BgaEscapeDir::NW : BgaEscapeDir::SW, p_exit,
                                     {ball.pos, {x_mid, ball.pos.y}, {x_bend, ball.pos.y + shift}, p_exit}, false);
                    }
                }
            }

            // 2. Dogbone / via-in-pad + multi-layer channel escape trajectories.
            if (via_ps < 0) continue;

            struct DogboneOpt {
                BgaEscapeDir dir;
                Vec2 via_pos;
                bool via_in_pad;
                bool non_primary;
            };
            std::vector<DogboneOpt> dogbones;
            if (bga.via_in_pad) {
                dogbones.push_back({primary_diag, ball.pos, true, false});
            }
            if (escape_opt.allow_octilinear_dogbone) {
                const auto [ux, uy] = dir_unit_offset(primary_diag);
                dogbones.push_back({primary_diag, {ball.pos.x + 0.5 * pitch * ux, ball.pos.y + 0.5 * pitch * uy}, false, false});
                // Add an alternate diagonal dogbone so obstacle-blocked primary sites have a fallback.
                const BgaEscapeDir alt_diag =
                    north_half ? (east_half ? BgaEscapeDir::SE : BgaEscapeDir::SW)
                               : (east_half ? BgaEscapeDir::NE : BgaEscapeDir::NW);
                const auto [ax, ay] = dir_unit_offset(alt_diag);
                dogbones.push_back({alt_diag, {ball.pos.x + 0.5 * pitch * ax, ball.pos.y + 0.5 * pitch * ay}, false, true});
            } else {
                const std::array<BgaEscapeDir, 4> cardinals = {
                    BgaEscapeDir::N, BgaEscapeDir::E, BgaEscapeDir::S, BgaEscapeDir::W};
                for (BgaEscapeDir d : cardinals) {
                    const auto [ux, uy] = dir_unit_offset(d);
                    dogbones.push_back({d, {ball.pos.x + 0.5 * pitch * ux, ball.pos.y + 0.5 * pitch * uy}, false, false});
                }
            }

            for (std::size_t li = 0; li < layers.size(); ++li) {
                const int layer = layers[li];
                if (layer == bga.pad_layer) continue;

                const double tw = resolve_track_width(board, bga, ball.net_index, layer);
                const double cl = resolve_clearance(board, bga, ball.net_index, layer);
                const double c_routed = detail::routed_clearance(board, ball.net_index, opt_m);
                const double via_clear_r =
                    std::max(via_dia * 0.5 + c_routed,
                             (via_drill > 0.0 ? via_drill * 0.5 + opt_m.hole_clearance_um : 0.0)) +
                    tw * 0.5 + 2.0;
                const double lane_sep = tw + c_routed + 2.0;
                const bool can_dual_lane =
                    escape_opt.allow_multi_lane_channels && (pitch >= 2.0 * via_clear_r + lane_sep);
                const double lane_delta = can_dual_lane ? (lane_sep * 0.5) : 0.0;

                std::vector<std::pair<int, double>> lanes;
                lanes.push_back({0, 0.0});
                if (can_dual_lane) {
                    lanes.push_back({-1, -lane_delta});
                    lanes.push_back({1, lane_delta});
                }

                for (const auto& db : dogbones) {
                    const double dx_db = db.via_pos.x - ball.pos.x;
                    const double dy_db = db.via_pos.y - ball.pos.y;
                    const double alt_chan_y = db.via_in_pad ? (ball.pos.y + (north_half ? pitch : -pitch))
                                                            : (ball.pos.y + 2.0 * dy_db);
                    const double alt_chan_x = db.via_in_pad ? (ball.pos.x + (east_half ? pitch : -pitch))
                                                            : (ball.pos.x + 2.0 * dx_db);

                    auto emit_channel = [&](BgaExitSide side, double base_chan, int lane_idx, double lane_off,
                                            bool primary_ch) {
                        const double target_axis = base_chan + lane_off;
                        std::vector<Vec2> pts;
                        Vec2 exit_pt{};
                        if (side == BgaExitSide::East || side == BgaExitSide::West) {
                            const double dir_x = (side == BgaExitSide::East) ? 1.0 : -1.0;
                            const double dy = std::abs(target_axis - db.via_pos.y);
                            const double jog_x = db.via_pos.x + dir_x * dy;
                            const double fin_x =
                                (side == BgaExitSide::East)
                                    ? std::max(exit_east_x, jog_x + 50.0)
                                    : std::min(exit_west_x, jog_x - 50.0);
                            exit_pt = {fin_x, target_axis};
                            pts.push_back(db.via_pos);
                            if (dy > 1e-6) pts.push_back({jog_x, target_axis});
                            pts.push_back(exit_pt);
                        } else {
                            const double dir_y = (side == BgaExitSide::North) ? 1.0 : -1.0;
                            const double dx = std::abs(target_axis - db.via_pos.x);
                            const double jog_y = db.via_pos.y + dir_y * dx;
                            const double fin_y =
                                (side == BgaExitSide::North)
                                    ? std::max(exit_north_y, jog_y + 50.0)
                                    : std::min(exit_south_y, jog_y - 50.0);
                            exit_pt = {target_axis, fin_y};
                            pts.push_back(db.via_pos);
                            if (dx > 1e-6) pts.push_back({target_axis, jog_y});
                            pts.push_back(exit_pt);
                        }

                        BgaEscapeCandidate c;
                        c.escape_layer = layer;
                        c.exit_side = side;
                        c.dogbone_dir = db.dir;
                        c.uses_via = true;
                        c.via_in_pad = db.via_in_pad;
                        c.via_padstack = via_ps;
                        c.via_pos = db.via_pos;
                        c.track_width_um = tw;
                        c.clearance_um = cl;
                        if (!db.via_in_pad) c.dogbone_pts = {ball.pos, db.via_pos};
                        c.escape_pts = std::move(pts);
                        c.exit_point = exit_pt;
                        c.lane_offset_idx = lane_idx;
                        push_candidate(std::move(c), preferred_rank, static_cast<int>(li), db.non_primary,
                                       primary_ch && !db.non_primary && lane_idx == 0);
                    };

                    // Emit channel exits for each allowed side.
                    for (int s = 0; s < 4; ++s) {
                        const auto side = static_cast<BgaExitSide>(s);
                        if (!bga.exit_sides[static_cast<std::size_t>(s)]) continue;
                        const bool is_horiz = (side == BgaExitSide::East || side == BgaExitSide::West);
                        const double primary_chan = is_horiz ? ball.pos.y : ball.pos.x;
                        const double alt_chan = is_horiz ? alt_chan_y : alt_chan_x;
                        for (const auto& [lidx, loff] : lanes) {
                            emit_channel(side, primary_chan, lidx, loff, true);
                        }
                        // Also emit adjacent channel slot on the primary lane for bus ordering / detouring.
                        if (std::abs(alt_chan - primary_chan) > 1.0) {
                            emit_channel(side, alt_chan, 0, 0.0, false);
                        }
                    }
                }
            }
        }
    }

    // Populate channel congestion demand per candidate from the deterministic channel census.
    for (std::size_t i = 0; i < out_batch.size(); ++i) {
        out_batch.channel_demand[i] = channel_ball_demand[out_batch.channel_id[i]];
    }
}

std::vector<BgaChunkTelemetry> score_bga_escape_batch_cpu(BgaCandidateBatch& batch,
                                                          const BgaScoringWeights& weights,
                                                          int threads,
                                                          std::uint32_t max_candidates_per_chunk) {
    const std::size_t n = batch.size();
    batch.scores.resize(n, 0);
    return run_chunked_parallel(n, threads, max_candidates_per_chunk, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            const std::int64_t len_um = (batch.length_nm[i] + 500) / 1000;
            const std::int64_t misalign_mm = (batch.target_misalign_nm[i] + 500000) / 1000000;
            batch.scores[i] =
                len_um * weights.length_per_um +
                static_cast<std::int64_t>(batch.via_count[i]) * weights.via_penalty +
                static_cast<std::int64_t>(batch.via_span_layers[i]) * weights.via_span_penalty +
                static_cast<std::int64_t>(batch.channel_demand[i]) * weights.congestion_penalty +
                static_cast<std::int64_t>(batch.crossing_inversions[i]) * weights.crossing_inversion_penalty +
                misalign_mm * weights.target_misalign_per_mm +
                static_cast<std::int64_t>(batch.ring_layer_mismatch[i]) * weights.ring_layer_penalty +
                static_cast<std::int64_t>(batch.non_primary_dogbone[i]) * weights.non_primary_dogbone_penalty;
        }
    });
}

bool verify_escape_pad_connectivity(const Board& board, const RouteResult& result, int pad_index) {
    if (pad_index < 0 || static_cast<std::size_t>(pad_index) >= board.pads.size()) return false;
    const Pad& pad = board.pads[static_cast<std::size_t>(pad_index)];
    if (pad.net < 0 || static_cast<std::size_t>(pad.net) >= board.nets.size() ||
        static_cast<std::size_t>(pad.net) >= result.nets.size()) {
        return false;
    }
    const NetRoute& nr = result.nets[static_cast<std::size_t>(pad.net)];
    if (nr.wires.empty() && nr.vias.empty()) return false;

    struct Item {
        LayerSpan span;
        Shape shape;
        bool is_pad = false;
    };
    auto layer_span = [](int layer) {
        return layer < 0 ? LayerSpan{-1, -1} : LayerSpan{layer, layer};
    };
    std::vector<Item> items;
    for (const auto& cs : pad.copper) items.push_back({layer_span(cs.layer), cs.shape, true});
    if (items.empty()) return false;

    const std::size_t first_routed = items.size();
    for (const auto& w : nr.wires) {
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            items.push_back({layer_span(w.layer), Shape::capsule(w.pts[k], w.pts[k + 1], w.width * 0.5), false});
        }
    }
    for (const auto& v : nr.vias) {
        if (v.padstack < 0 || static_cast<std::size_t>(v.padstack) >= board.vias.size()) continue;
        const ViaPadstack& vp = board.vias[static_cast<std::size_t>(v.padstack)];
        items.push_back({effective_via_span(board, vp), Shape::circle(v.pos, vp.diameter * 0.5), false});
    }
    if (items.size() == first_routed) return false;

    std::vector<int> parent(items.size());
    std::iota(parent.begin(), parent.end(), 0);
    auto find_root = [&](int x) {
        while (parent[static_cast<std::size_t>(x)] != x) {
            parent[static_cast<std::size_t>(x)] = parent[static_cast<std::size_t>(parent[static_cast<std::size_t>(x)])];
            x = parent[static_cast<std::size_t>(x)];
        }
        return x;
    };
    auto unite = [&](int a, int b) {
        a = find_root(a);
        b = find_root(b);
        if (a != b) parent[static_cast<std::size_t>(a)] = b;
    };
    for (std::size_t i = 1; i < first_routed; ++i) unite(0, static_cast<int>(i));

    for (std::size_t i = 0; i < items.size(); ++i) {
        for (std::size_t j = i + 1; j < items.size(); ++j) {
            if (!spans_overlap(items[i].span, items[j].span)) continue;
            if (dist_shape_shape(items[i].shape, items[j].shape) <= kZeroGap) {
                unite(static_cast<int>(i), static_cast<int>(j));
            }
        }
    }

    const int pad_root = find_root(0);
    for (std::size_t i = first_routed; i < items.size(); ++i) {
        if (find_root(static_cast<int>(i)) == pad_root) return true;
    }
    return false;
}

std::string hash_route_result_sha256(const RouteResult& result) {
    Sha256 sha;
    sha.update_i64(static_cast<std::int64_t>(result.nets.size()));
    for (std::size_t ni = 0; ni < result.nets.size(); ++ni) {
        const NetRoute& nr = result.nets[ni];
        sha.update_i64(static_cast<std::int64_t>(ni));
        sha.update_i64(static_cast<std::int64_t>(nr.wires.size()));
        for (const auto& w : nr.wires) {
            sha.update_i32(w.layer);
            sha.update_i64(quantize_nm(w.width));
            sha.update_i64(static_cast<std::int64_t>(w.pts.size()));
            for (const Vec2& p : w.pts) {
                sha.update_i64(quantize_nm(p.x));
                sha.update_i64(quantize_nm(p.y));
            }
        }
        sha.update_i64(static_cast<std::int64_t>(nr.vias.size()));
        for (const auto& v : nr.vias) {
            sha.update_i32(v.padstack);
            sha.update_i64(quantize_nm(v.pos.x));
            sha.update_i64(quantize_nm(v.pos.y));
        }
    }
    return sha.hex();
}

BgaEscapeResult solve_bga_escapes_cpu_authoritative(const Board& board,
                                                    const std::vector<BgaArraySpec>& bgas,
                                                    const RouterOptions& router_opt,
                                                    const BgaEscapeOptions& escape_opt,
                                                    RouteResult& out_route) {
    BgaEscapeResult res;
    if (board.layers.empty()) {
        res.error = "board has no copper layers";
        return res;
    }
    for (const auto& bga : bgas) {
        if (bga.pitch_nm <= 0 || bga.rows <= 0 || bga.cols <= 0) {
            res.error = "invalid BGA array pitch or dimensions";
            return res;
        }
        if (bga.pad_layer < 0 || static_cast<std::size_t>(bga.pad_layer) >= board.layers.size()) {
            res.error = "BGA pad_layer out of board layer range";
            return res;
        }
    }

    if (out_route.nets.size() != board.nets.size()) {
        out_route.nets.assign(board.nets.size(), NetRoute{});
    }
    if (bgas.empty()) {
        res.ok = true;
        res.result_sha256 = hash_route_result_sha256(out_route);
        res.result_hash = hash64_from_sha256_hex(res.result_sha256);
        return res;
    }

    // 1. Enumerate candidates and populate the flat SoA batch.
    std::vector<BgaEscapeCandidate> candidates;
    BgaCandidateBatch batch;
    enumerate_bga_escape_candidates(board, bgas, router_opt, escape_opt, candidates, batch);
    res.candidates_generated = static_cast<int>(candidates.size());

    // 2. Score the batch (CPU reference or untrusted advisory callback with strict validation).
    bool used_advisory = false;
    if (escape_opt.advisory_scorer) {
        std::vector<std::int64_t> advisory_scores;
        escape_opt.advisory_scorer(batch, advisory_scores);
        if (advisory_scores.size() != batch.size()) {
            ++res.advisory_anomalies_rejected;
            res.chunks = score_bga_escape_batch_cpu(
                batch, escape_opt.weights, escape_opt.threads, escape_opt.max_candidates_per_chunk);
        } else {
            // Compute CPU reference scores only for sanitizing sentinel/overflow values.
            BgaCandidateBatch ref_batch = batch;
            res.chunks = score_bga_escape_batch_cpu(
                ref_batch, escape_opt.weights, escape_opt.threads, escape_opt.max_candidates_per_chunk);
            batch.scores.resize(batch.size());
            for (std::size_t i = 0; i < batch.size(); ++i) {
                const std::int64_t s = advisory_scores[i];
                if (s == std::numeric_limits<std::int64_t>::min() ||
                    s == std::numeric_limits<std::int64_t>::max()) {
                    ++res.advisory_anomalies_rejected;
                    batch.scores[i] = ref_batch.scores[i];
                } else {
                    batch.scores[i] = s;
                }
            }
            used_advisory = true;
        }
    } else {
        res.chunks = score_bga_escape_batch_cpu(
            batch, escape_opt.weights, escape_opt.threads, escape_opt.max_candidates_per_chunk);
    }

    for (std::size_t i = 0; i < candidates.size(); ++i) {
        candidates[i].fixed_point_score = batch.scores[i];
    }

    // Group candidate indices per (bga_idx, ball_idx).
    struct BallWork {
        int bga_idx = 0;
        int ball_idx = 0;
        int ring = 0;
        std::vector<std::size_t> cand_indices;
    };
    std::vector<BallWork> work;
    std::vector<std::size_t> bga_ball_base(bgas.size(), 0);
    for (std::size_t bi = 0; bi < bgas.size(); ++bi) {
        bga_ball_base[bi] = work.size();
        for (std::size_t ki = 0; ki < bgas[bi].balls.size(); ++ki) {
            const BgaBallSpec& ball = bgas[bi].balls[ki];
            ++res.total_balls;
            if (ball.ring == 0) ++res.outer_ring_total;
            work.push_back({static_cast<int>(bi), static_cast<int>(ki), ball.ring, {}});
        }
    }
    for (std::size_t ci = 0; ci < candidates.size(); ++ci) {
        const auto& c = candidates[ci];
        const std::size_t slot = bga_ball_base[static_cast<std::size_t>(c.bga_idx)] + static_cast<std::size_t>(c.ball_idx);
        work[slot].cand_indices.push_back(ci);
    }

    // Process balls in canonical outer-ring-first deterministic order.
    std::sort(work.begin(), work.end(), [](const BallWork& a, const BallWork& b) {
        return std::tie(a.ring, a.bga_idx, a.ball_idx) < std::tie(b.ring, b.bga_idx, b.ball_idx);
    });

    // Build exact static checker and spatial committed-copper index.
    const RouterOptions opt_m = detail::with_margin(router_opt);
    const detail::StaticChecker static_checker(board, opt_m);
    double max_pitch = 1000.0;
    for (const auto& bga : bgas) max_pitch = std::max(max_pitch, static_cast<double>(bga.pitch_nm) / 1000.0);
    double max_reach = opt_m.edge_clearance_um;
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        max_reach = std::max(max_reach, detail::routed_clearance(board, static_cast<int>(ni), opt_m));
    }
    double max_drill = 0.0;
    for (const auto& vp : board.vias) max_drill = std::max(max_drill, vp.drill);
    max_reach = std::max({max_reach, opt_m.hole_clearance_um + max_drill * 0.5, opt_m.hole_to_hole_um + max_drill});

    CommittedGrid committed(max_pitch);
    // Track committed peers per (bga_idx, bus_group_id, exit_side) for dynamic crossing-inversion scoring.
    struct CommittedBusExit {
        Vec2 exit_point{};
        Vec2 target_centroid{};
    };
    std::map<std::tuple<int, int, int>, std::vector<CommittedBusExit>> committed_bus_exits;

    // Track per-net rollback checkpoints in case final verify_routes() flags anything.
    std::vector<std::size_t> orig_wire_counts(out_route.nets.size(), 0);
    std::vector<std::size_t> orig_via_counts(out_route.nets.size(), 0);
    for (std::size_t ni = 0; ni < out_route.nets.size(); ++ni) {
        orig_wire_counts[ni] = out_route.nets[ni].wires.size();
        orig_via_counts[ni] = out_route.nets[ni].vias.size();
    }

    std::vector<CommittedCopperPiece> pieces;
    for (auto& bw : work) {
        const BgaArraySpec& bga = bgas[static_cast<std::size_t>(bw.bga_idx)];
        const BgaBallSpec& ball = bga.balls[static_cast<std::size_t>(bw.ball_idx)];

        // Adjust dynamic bus crossing inversions against already-committed peers.
        auto effective_score = [&](std::size_t ci) -> std::int64_t {
            const BgaEscapeCandidate& c = candidates[ci];
            std::int64_t sc = c.fixed_point_score;
            if (!used_advisory && ball.bus_group_id >= 0 && ball.has_target_centroid &&
                escape_opt.weights.crossing_inversion_penalty > 0) {
                const auto key = std::make_tuple(bw.bga_idx, ball.bus_group_id, static_cast<int>(c.exit_side));
                const auto it = committed_bus_exits.find(key);
                if (it != committed_bus_exits.end()) {
                    int dyn_inv = 0;
                    const double my_e = side_axis_coord(c.exit_point, c.exit_side);
                    const double my_t = side_axis_coord(ball.target_centroid, c.exit_side);
                    for (const auto& peer : it->second) {
                        const double de = my_e - side_axis_coord(peer.exit_point, c.exit_side);
                        const double dt = my_t - side_axis_coord(peer.target_centroid, c.exit_side);
                        if ((de > 1.0 && dt < -1.0) || (de < -1.0 && dt > 1.0)) ++dyn_inv;
                    }
                    sc += static_cast<std::int64_t>(dyn_inv) * escape_opt.weights.crossing_inversion_penalty;
                }
            }
            return sc;
        };

        // Canonical deterministic tie-break: (effective_score, bga_idx, ball_idx, candidate_idx).
        std::sort(bw.cand_indices.begin(), bw.cand_indices.end(), [&](std::size_t a, std::size_t b) {
            const std::int64_t sa = effective_score(a);
            const std::int64_t sb = effective_score(b);
            const auto& ca = candidates[a];
            const auto& cb = candidates[b];
            return std::tie(sa, ca.bga_idx, ca.ball_idx, ca.candidate_idx) <
                   std::tie(sb, cb.bga_idx, cb.ball_idx, cb.candidate_idx);
        });

        for (std::size_t ci : bw.cand_indices) {
            const BgaEscapeCandidate& cand = candidates[ci];
            build_candidate_pieces(board, bga, cand, opt_m, pieces);

            if (!static_check_candidate(board, bga, cand, static_checker, pieces)) {
                ++res.candidates_rejected_static;
                if (used_advisory) ++res.advisory_anomalies_rejected;
                continue;
            }

            bool hit_dynamic = false;
            for (const auto& p : pieces) {
                if (committed.conflicts(p, opt_m, max_reach)) {
                    hit_dynamic = true;
                    break;
                }
            }
            if (hit_dynamic) {
                ++res.candidates_rejected_conflict;
                if (used_advisory) ++res.advisory_anomalies_rejected;
                continue;
            }

            // Accept candidate into committed set.
            for (const auto& p : pieces) committed.add(p);
            if (ball.bus_group_id >= 0 && ball.has_target_centroid) {
                const auto key = std::make_tuple(bw.bga_idx, ball.bus_group_id, static_cast<int>(cand.exit_side));
                committed_bus_exits[key].push_back({cand.exit_point, ball.target_centroid});
            }
            res.chosen.push_back(cand);
            ++res.escaped_balls;
            if (ball.ring == 0) ++res.outer_ring_escaped;
            break;
        }
    }

    // Sort chosen candidates in canonical (bga_idx, ball_idx) order before emitting copper.
    std::sort(res.chosen.begin(), res.chosen.end(), [](const BgaEscapeCandidate& a, const BgaEscapeCandidate& b) {
        return std::tie(a.bga_idx, a.ball_idx, a.candidate_idx) < std::tie(b.bga_idx, b.ball_idx, b.candidate_idx);
    });

    // Compute exact post-selection crossing inversions across committed bus exits.
    for (const auto& [key, exits] : committed_bus_exits) {
        const auto side = static_cast<BgaExitSide>(std::get<2>(key));
        for (std::size_t i = 0; i < exits.size(); ++i) {
            for (std::size_t j = i + 1; j < exits.size(); ++j) {
                const double de = side_axis_coord(exits[i].exit_point, side) -
                                  side_axis_coord(exits[j].exit_point, side);
                const double dt = side_axis_coord(exits[i].target_centroid, side) -
                                  side_axis_coord(exits[j].target_centroid, side);
                if ((de > 1.0 && dt < -1.0) || (de < -1.0 && dt > 1.0)) {
                    ++res.total_crossing_inversions;
                }
            }
        }
    }

    // Materialize committed candidates into RouteResult.
    for (const auto& cand : res.chosen) {
        if (cand.net_index < 0 || static_cast<std::size_t>(cand.net_index) >= out_route.nets.size()) continue;
        const BgaArraySpec& bga = bgas[static_cast<std::size_t>(cand.bga_idx)];
        NetRoute& nr = out_route.nets[static_cast<std::size_t>(cand.net_index)];
        if (cand.dogbone_pts.size() >= 2) {
            nr.wires.push_back({bga.pad_layer, cand.track_width_um, cand.dogbone_pts});
        }
        if (cand.uses_via) {
            nr.vias.push_back({cand.via_padstack, cand.via_pos});
        }
        if (cand.escape_pts.size() >= 2) {
            nr.wires.push_back({cand.escape_layer, cand.track_width_um, cand.escape_pts});
        }
    }

    // Defense-in-depth full verify_routes() certification.
    if (escape_opt.require_verify_routes) {
        const std::vector<Violation> violations = verify_routes(board, out_route, router_opt);
        res.verify_violations = static_cast<int>(violations.size());
        if (!violations.empty()) {
            // Roll back any violating nets' newly added escape copper.
            std::vector<bool> drop_net(out_route.nets.size(), false);
            for (const auto& v : violations) {
                if (v.net_a >= 0 && static_cast<std::size_t>(v.net_a) < drop_net.size()) {
                    drop_net[static_cast<std::size_t>(v.net_a)] = true;
                }
                if (v.net_b >= 0 && static_cast<std::size_t>(v.net_b) < drop_net.size()) {
                    drop_net[static_cast<std::size_t>(v.net_b)] = true;
                }
            }
            for (std::size_t ni = 0; ni < out_route.nets.size(); ++ni) {
                if (!drop_net[ni]) continue;
                out_route.nets[ni].wires.resize(orig_wire_counts[ni]);
                out_route.nets[ni].vias.resize(orig_via_counts[ni]);
            }
            res.error = "verify_routes flagged violations on committed escapes";
        }
    }

    // Certify pad copper connectivity for every committed escape.
    if (escape_opt.require_copper_connected) {
        for (const auto& cand : res.chosen) {
            if (cand.pad_index >= 0 && !verify_escape_pad_connectivity(board, out_route, cand.pad_index)) {
                ++res.copper_continuity_failures;
            }
        }
    }

    res.result_sha256 = hash_route_result_sha256(out_route);
    res.result_hash = hash64_from_sha256_hex(res.result_sha256);
    res.ok = (res.verify_violations == 0 && res.copper_continuity_failures == 0);
    return res;
}

// ---------------------------------------------------------------------------
// Part 2: Multi-Layer Assignment Macro (GAP-LA)
// ---------------------------------------------------------------------------

void build_layer_assign_batch(const LayerAssignProblem& problem,
                              const std::vector<int>& current_assignment,
                              LayerAssignBatch& out_batch) {
    out_batch = LayerAssignBatch{};
    const std::size_t n_nets = problem.nets.size();
    const std::size_t n_layers = problem.layers.size();
    if (n_nets == 0 || n_layers == 0 || problem.tile_nx <= 0 || problem.tile_ny <= 0) return;

    const std::size_t n_tiles = static_cast<std::size_t>(problem.tile_nx) * static_cast<std::size_t>(problem.tile_ny);
    std::vector<std::vector<int>> demand(n_layers, std::vector<int>(n_tiles, 0));

    // Precompute per-net tile spans and current demand map.
    std::vector<std::array<int, 4>> spans(n_nets);
    std::unordered_map<int, std::vector<int>> bus_layer_counts;
    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        int tx0 = 0, ty0 = 0, tx1 = 0, ty1 = 0;
        net_tile_range(problem, problem.nets[ni].bbox_um, tx0, ty0, tx1, ty1);
        spans[ni] = {tx0, ty0, tx1, ty1};
        if (ni < current_assignment.size()) {
            const int cur_l = current_assignment[ni];
            if (cur_l >= 0 && static_cast<std::size_t>(cur_l) < n_layers) {
                for (int ty = ty0; ty <= ty1; ++ty) {
                    for (int tx = tx0; tx <= tx1; ++tx) {
                        ++demand[static_cast<std::size_t>(cur_l)][static_cast<std::size_t>(ty * problem.tile_nx + tx)];
                    }
                }
                if (problem.nets[ni].bus_group_id >= 0) {
                    auto& counts = bus_layer_counts[problem.nets[ni].bus_group_id];
                    if (counts.size() < n_layers) counts.assign(n_layers, 0);
                    ++counts[static_cast<std::size_t>(cur_l)];
                }
            }
        }
    }

    const std::size_t total = n_nets * n_layers;
    out_batch.net_idx.reserve(total);
    out_batch.layer_idx.reserve(total);
    out_batch.tile_overflow_delta.reserve(total);
    out_batch.via_span_cost.reserve(total);
    out_batch.non_pref_dir_penalty.reserve(total);
    out_batch.ref_plane_dist_penalty.reserve(total);
    out_batch.bus_mismatch_penalty.reserve(total);
    out_batch.legal.reserve(total);
    out_batch.scores.assign(total, 0);

    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        const LayerAssignNet& net = problem.nets[ni];
        const int cur_l = (ni < current_assignment.size()) ? current_assignment[ni] : -1;
        const int crit = std::max<std::int32_t>(1, net.criticality_weight);
        const double dx = net.bbox_um.empty() ? 0.0 : std::max(0.0, net.bbox_um.x1 - net.bbox_um.x0);
        const double dy = net.bbox_um.empty() ? 0.0 : std::max(0.0, net.bbox_um.y1 - net.bbox_um.y0);
        const bool predominantly_h = (dx >= dy);
        const bool predominantly_v = (dy > dx);
        const auto [tx0, ty0, tx1, ty1] = spans[ni];

        int bus_dominant_layer = -1;
        int bus_dominant_count = 0;
        if (net.bus_group_id >= 0) {
            const auto it = bus_layer_counts.find(net.bus_group_id);
            if (it != bus_layer_counts.end()) {
                for (std::size_t li = 0; li < it->second.size(); ++li) {
                    const int c = it->second[li] - (static_cast<int>(li) == cur_l ? 1 : 0);
                    if (c > bus_dominant_count) {
                        bus_dominant_count = c;
                        bus_dominant_layer = static_cast<int>(li);
                    }
                }
            }
        }

        for (std::size_t li = 0; li < n_layers; ++li) {
            const LayerAssignLayerSpec& ls = problem.layers[li];
            const bool is_legal = layer_legal_for_net(problem, net, static_cast<int>(li));
            int max_ovf = 0;
            const int cap = std::max(1, ls.capacity_per_tile);
            for (int ty = ty0; ty <= ty1; ++ty) {
                for (int tx = tx0; tx <= tx1; ++tx) {
                    const std::size_t tidx = static_cast<std::size_t>(ty * problem.tile_nx + tx);
                    int d = demand[li][tidx];
                    if (static_cast<int>(li) != cur_l) ++d;
                    if (d > cap) max_ovf = std::max(max_ovf, d - cap);
                }
            }
            const int via_span =
                (std::abs(ls.layer_index - net.source_layer) + std::abs(ls.layer_index - net.target_layer)) * crit;
            const int non_pref =
                ((predominantly_h && !ls.prefer_horizontal) || (predominantly_v && ls.prefer_horizontal)) ? crit : 0;
            const int ref_dist = compute_ref_plane_distance(net, ls) * crit;
            const int bus_mismatch =
                (bus_dominant_layer >= 0 && bus_dominant_layer != static_cast<int>(li)) ? 1 : 0;

            out_batch.net_idx.push_back(static_cast<std::int32_t>(ni));
            out_batch.layer_idx.push_back(static_cast<std::int32_t>(li));
            out_batch.tile_overflow_delta.push_back(max_ovf);
            out_batch.via_span_cost.push_back(via_span);
            out_batch.non_pref_dir_penalty.push_back(non_pref);
            out_batch.ref_plane_dist_penalty.push_back(ref_dist);
            out_batch.bus_mismatch_penalty.push_back(bus_mismatch);
            out_batch.legal.push_back(is_legal ? 1u : 0u);
        }
    }
}

std::vector<BgaChunkTelemetry> score_layer_assign_batch_cpu(LayerAssignBatch& batch,
                                                            const LayerAssignWeights& weights,
                                                            int threads,
                                                            std::uint32_t max_candidates_per_chunk) {
    const std::size_t n = batch.size();
    batch.scores.resize(n, 0);
    constexpr std::int64_t kIllegalPenalty = std::numeric_limits<std::int64_t>::max() / 4;
    return run_chunked_parallel(n, threads, max_candidates_per_chunk, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            if (batch.legal[i] == 0u) {
                batch.scores[i] = kIllegalPenalty;
                continue;
            }
            batch.scores[i] =
                static_cast<std::int64_t>(batch.tile_overflow_delta[i]) * weights.alpha_overflow +
                static_cast<std::int64_t>(batch.via_span_cost[i]) * weights.beta_via_span +
                static_cast<std::int64_t>(batch.non_pref_dir_penalty[i]) * weights.gamma_non_pref_dir +
                static_cast<std::int64_t>(batch.ref_plane_dist_penalty[i]) * weights.delta_ref_plane_dist +
                static_cast<std::int64_t>(batch.bus_mismatch_penalty[i]) * weights.bus_cohesion_penalty;
        }
    });
}

LayerAssignResult solve_layer_assignment_cpu_authoritative(const LayerAssignProblem& problem,
                                                           const LayerAssignOptions& opt) {
    LayerAssignResult res;
    if (problem.layers.size() < 2) {
        res.error = "layer assignment requires at least 2 copper layers";
        return res;
    }
    if (problem.tile_nx <= 0 || problem.tile_ny <= 0) {
        res.error = "invalid congestion tile dimensions";
        return res;
    }
    const std::size_t n_layers = problem.layers.size();
    bool has_signal_layer = false;
    for (const auto& ls : problem.layers) {
        if (!ls.is_plane) {
            has_signal_layer = true;
            break;
        }
    }
    if (!has_signal_layer) {
        res.error = "no signal routing layers available";
        return res;
    }

    const std::size_t n_nets = problem.nets.size();
    res.assigned_layer.assign(n_nets, -1);
    res.nets_per_layer.assign(n_layers, 0);
    res.peak_tile_demand_per_layer.assign(n_layers, 0);

    if (n_nets == 0) {
        res.ok = true;
        Sha256 sha;
        sha.update_i64(0);
        res.result_sha256 = sha.hex();
        return res;
    }

    // Canonical deterministic net processing order: fixed-layer nets first, then highest criticality,
    // longest wirelength, lowest net index.
    std::vector<std::size_t> net_order(n_nets);
    std::iota(net_order.begin(), net_order.end(), 0);
    std::sort(net_order.begin(), net_order.end(), [&](std::size_t a, std::size_t b) {
        const auto& na = problem.nets[a];
        const auto& nb = problem.nets[b];
        const int fa = na.fixed_layer >= 0 ? 0 : 1;
        const int fb = nb.fixed_layer >= 0 ? 0 : 1;
        return std::tie(fa, nb.criticality_weight, nb.wirelength_nm, a) <
               std::tie(fb, na.criticality_weight, na.wirelength_nm, b);
    });

    const std::size_t n_tiles = static_cast<std::size_t>(problem.tile_nx) * static_cast<std::size_t>(problem.tile_ny);
    std::vector<std::vector<int>> demand(n_layers, std::vector<int>(n_tiles, 0));
    std::vector<std::array<int, 4>> spans(n_nets);
    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        int tx0 = 0, ty0 = 0, tx1 = 0, ty1 = 0;
        net_tile_range(problem, problem.nets[ni].bbox_um, tx0, ty0, tx1, ty1);
        spans[ni] = {tx0, ty0, tx1, ty1};
    }

    auto update_demand = [&](std::size_t ni, int li, int delta) {
        if (li < 0 || static_cast<std::size_t>(li) >= n_layers) return;
        const auto [tx0, ty0, tx1, ty1] = spans[ni];
        for (int ty = ty0; ty <= ty1; ++ty) {
            for (int tx = tx0; tx <= tx1; ++tx) {
                demand[static_cast<std::size_t>(li)][static_cast<std::size_t>(ty * problem.tile_nx + tx)] += delta;
            }
        }
    };

    auto live_overflow_and_load = [&](std::size_t ni, int li, int current_l) -> std::pair<int, int> {
        const auto [tx0, ty0, tx1, ty1] = spans[ni];
        const int cap = std::max(1, problem.layers[static_cast<std::size_t>(li)].capacity_per_tile);
        int max_ovf = 0;
        int max_load = 0;
        for (int ty = ty0; ty <= ty1; ++ty) {
            for (int tx = tx0; tx <= tx1; ++tx) {
                int d = demand[static_cast<std::size_t>(li)][static_cast<std::size_t>(ty * problem.tile_nx + tx)];
                if (li != current_l) ++d;
                max_load = std::max(max_load, d);
                if (d > cap) max_ovf = std::max(max_ovf, d - cap);
            }
        }
        return {max_ovf, max_load};
    };

    const int total_passes = 1 + std::max(0, opt.refinement_passes);
    std::vector<int> current_assign(n_nets, -1);

    for (int pass = 0; pass < total_passes; ++pass) {
        LayerAssignBatch batch;
        build_layer_assign_batch(problem, current_assign, batch);

        bool use_advisory = false;
        std::vector<std::int64_t> advisory_scores;
        if (opt.advisory_scorer) {
            opt.advisory_scorer(batch, advisory_scores);
            if (advisory_scores.size() != batch.size()) {
                ++res.advisory_anomalies_rejected;
            } else {
                use_advisory = true;
            }
        }

        auto pass_chunks = score_layer_assign_batch_cpu(
            batch, problem.weights, opt.threads, opt.max_candidates_per_chunk);
        res.chunks.insert(res.chunks.end(), pass_chunks.begin(), pass_chunks.end());

        if (use_advisory) {
            for (std::size_t i = 0; i < batch.size(); ++i) {
                if (batch.legal[i] == 0u) {
                    if (advisory_scores[i] < batch.scores[i]) {
                        ++res.advisory_anomalies_rejected;
                    }
                } else if (advisory_scores[i] == std::numeric_limits<std::int64_t>::min() ||
                           advisory_scores[i] == std::numeric_limits<std::int64_t>::max()) {
                    ++res.advisory_anomalies_rejected;
                } else {
                    batch.scores[i] = advisory_scores[i];
                }
            }
        }

        bool moved_any = false;
        for (std::size_t ni : net_order) {
            const int old_l = current_assign[ni];
            int best_l = -1;
            std::int64_t best_cost = std::numeric_limits<std::int64_t>::max();
            int best_load = std::numeric_limits<int>::max();

            for (std::size_t li = 0; li < n_layers; ++li) {
                const std::size_t bi = ni * n_layers + li;
                if (batch.legal[bi] == 0u || !layer_legal_for_net(problem, problem.nets[ni], static_cast<int>(li))) {
                    continue;
                }
                // Combine live CPU-authoritative tile overflow with batch objective terms.
                const auto [live_ovf, live_load] = live_overflow_and_load(ni, static_cast<int>(li), old_l);
                const std::int64_t batch_ovf_term =
                    static_cast<std::int64_t>(batch.tile_overflow_delta[bi]) * problem.weights.alpha_overflow;
                const std::int64_t live_ovf_term =
                    static_cast<std::int64_t>(live_ovf) * problem.weights.alpha_overflow;
                // Add mild congestion-balancing tie-break proportional to live tile load so multi-layer
                // assignments spread evenly before overflow occurs.
                const std::int64_t cost =
                    (batch.scores[bi] - batch_ovf_term) + live_ovf_term +
                    static_cast<std::int64_t>(live_load) * 500;
                const int li_i = static_cast<int>(li);
                if (best_l < 0 || std::tie(cost, live_load, li_i) < std::tie(best_cost, best_load, best_l)) {
                    best_l = li_i;
                    best_cost = cost;
                    best_load = live_load;
                }
            }

            if (best_l >= 0 && best_l != old_l) {
                if (old_l >= 0) update_demand(ni, old_l, -1);
                update_demand(ni, best_l, +1);
                current_assign[ni] = best_l;
                moved_any = true;
            }
        }
        if (pass > 0 && !moved_any) break;
    }

    // Finalize metrics and canonical SHA-256.
    bool all_assigned = true;
    int global_max_ovf = 0;
    std::int64_t total_via_span = 0;
    std::int64_t total_non_pref = 0;
    std::int64_t total_ref_dist = 0;

    for (std::size_t li = 0; li < n_layers; ++li) {
        int peak = 0;
        const int cap = std::max(1, problem.layers[li].capacity_per_tile);
        for (int d : demand[li]) {
            peak = std::max(peak, d);
            if (d > cap) global_max_ovf = std::max(global_max_ovf, d - cap);
        }
        res.peak_tile_demand_per_layer[li] = peak;
    }

    Sha256 sha;
    sha.update_i64(static_cast<std::int64_t>(n_nets));
    for (std::size_t ni = 0; ni < n_nets; ++ni) {
        const int li = current_assign[ni];
        if (li < 0) {
            all_assigned = false;
            res.assigned_layer[ni] = -1;
            sha.update_i32(-1);
            continue;
        }
        const LayerAssignLayerSpec& ls = problem.layers[static_cast<std::size_t>(li)];
        res.assigned_layer[ni] = ls.layer_index;
        ++res.nets_per_layer[static_cast<std::size_t>(li)];
        sha.update_i32(ls.layer_index);

        const LayerAssignNet& net = problem.nets[ni];
        const int crit = std::max<std::int32_t>(1, net.criticality_weight);
        total_via_span += static_cast<std::int64_t>(
                              std::abs(ls.layer_index - net.source_layer) +
                              std::abs(ls.layer_index - net.target_layer)) *
                          crit;
        const double dx = net.bbox_um.empty() ? 0.0 : std::max(0.0, net.bbox_um.x1 - net.bbox_um.x0);
        const double dy = net.bbox_um.empty() ? 0.0 : std::max(0.0, net.bbox_um.y1 - net.bbox_um.y0);
        if ((dx >= dy && !ls.prefer_horizontal) || (dy > dx && ls.prefer_horizontal)) {
            total_non_pref += crit;
        }
        total_ref_dist += static_cast<std::int64_t>(compute_ref_plane_distance(net, ls)) * crit;
    }

    res.max_tile_overflow = global_max_ovf;
    res.total_via_span_cost = total_via_span;
    res.total_objective =
        static_cast<std::int64_t>(global_max_ovf) * problem.weights.alpha_overflow +
        total_via_span * problem.weights.beta_via_span +
        total_non_pref * problem.weights.gamma_non_pref_dir +
        total_ref_dist * problem.weights.delta_ref_plane_dist;
    res.result_sha256 = sha.hex();
    res.ok = all_assigned;
    if (!all_assigned) res.error = "one or more nets had no legal routing layer";
    return res;
}

// ---------------------------------------------------------------------------
// Part 3: Synthetic 8-16-Layer Multi-BGA Carrier Generator & Batch Census
// ---------------------------------------------------------------------------

SyntheticCarrierBoard make_synthetic_multibga_carrier(const CarrierGeneratorConfig& cfg) {
    SyntheticCarrierBoard out;
    const int gx = std::max(1, cfg.bga_grid_x);
    const int gy = std::max(1, cfg.bga_grid_y);
    const int rows = std::max(2, cfg.bga_rows);
    const int cols = std::max(2, cfg.bga_cols);
    const int n_layers = std::clamp(cfg.copper_layers, 2, 64);
    const std::int64_t pitch_nm = cfg.pitch_nm > 0 ? cfg.pitch_nm : 1000000;
    const double pitch = static_cast<double>(pitch_nm) / 1000.0;
    const double spacing = std::max(4000.0, cfg.bga_spacing_mm * 1000.0);
    const double margin = std::max(3000.0, cfg.board_margin_mm * 1000.0);
    const double pad_dia = std::clamp(cfg.pad_diameter_um, 100.0, pitch * 0.6);
    const double track_w = cfg.track_width_um > 0.0 ? cfg.track_width_um : 100.0;
    const double clearance = cfg.clearance_um > 0.0 ? cfg.clearance_um : 100.0;
    const double via_dia = cfg.via_diameter_um > 0.0 ? cfg.via_diameter_um : 300.0;
    const double via_drill = cfg.via_drill_um > 0.0 ? cfg.via_drill_um : 150.0;
    const int bus_width = std::max(1, cfg.bus_width);

    Board& b = out.board;
    b.name = "synthetic_multibga_carrier";
    b.default_width = track_w;
    b.default_clearance = clearance;

    // 1. Stackup layers (signal + reference planes).
    const std::vector<bool> is_plane = make_plane_mask(n_layers, cfg.include_reference_planes);
    std::vector<int> signal_layers;
    for (int l = 0; l < n_layers; ++l) {
        Layer layer;
        if (l == 0) layer.name = "F.Cu";
        else if (l == n_layers - 1) layer.name = "B.Cu";
        else layer.name = "In" + std::to_string(l) + ".Cu";
        layer.power = is_plane[static_cast<std::size_t>(l)];
        b.layers.push_back(layer);
        if (layer.power) ++out.plane_layers;
        else {
            ++out.signal_layers;
            signal_layers.push_back(l);
        }
    }

    // 2. Via padstack.
    ViaPadstack vp;
    vp.name = "Via[0-" + std::to_string(n_layers - 1) + "]_" +
              std::to_string(static_cast<int>(std::llround(via_dia))) + ":" +
              std::to_string(static_cast<int>(std::llround(via_drill))) + "_um";
    vp.diameter = via_dia;
    vp.drill = via_drill;
    vp.top = 0;
    vp.bot = n_layers - 1;
    vp.kind = ViaKind::Through;
    b.vias.push_back(vp);

    // 3. Board outline enclosing all BGAs + escape margins + optional perimeter pads.
    const double bga_w = static_cast<double>(cols - 1) * pitch;
    const double bga_h = static_cast<double>(rows - 1) * pitch;
    const double eff_margin = cfg.add_perimeter_breakout_pads ? std::max(margin, pitch * 2.5 + 1500.0) : margin;
    const double total_w = static_cast<double>(gx) * bga_w + static_cast<double>(gx - 1) * spacing + 2.0 * eff_margin;
    const double total_h = static_cast<double>(gy) * bga_h + static_cast<double>(gy - 1) * spacing + 2.0 * eff_margin;
    b.boundaries.push_back({{0.0, 0.0}, {total_w, 0.0}, {total_w, total_h}, {0.0, total_h}});

    // 4. Create BGA arrays and pads.
    const int n_bgas = gx * gy;
    out.bgas.reserve(static_cast<std::size_t>(n_bgas));
    for (int by = 0; by < gy; ++by) {
        for (int bx = 0; bx < gx; ++bx) {
            const int bga_id = by * gx + bx;
            BgaArraySpec spec;
            spec.ref = "U" + std::to_string(bga_id + 1);
            spec.rows = rows;
            spec.cols = cols;
            spec.pitch_nm = pitch_nm;
            spec.pad_diameter_um = pad_dia;
            spec.origin_um = {
                eff_margin + static_cast<double>(bx) * (bga_w + spacing),
                eff_margin + static_cast<double>(by) * (bga_h + spacing),
            };
            spec.bbox_um = {spec.origin_um.x, spec.origin_um.y, spec.origin_um.x + bga_w, spec.origin_um.y + bga_h};
            spec.pad_layer = 0;
            spec.routing_layers = signal_layers;
            spec.default_track_width_um = track_w;
            spec.default_clearance_um = clearance;
            spec.via_padstack = 0;
            spec.via_diameter_um = via_dia;
            spec.via_drill_um = via_drill;
            spec.balls.reserve(static_cast<std::size_t>(rows * cols));

            for (int r = 0; r < rows; ++r) {
                for (int c = 0; c < cols; ++c) {
                    const Vec2 pos{spec.origin_um.x + static_cast<double>(c) * pitch,
                                   spec.origin_um.y + static_cast<double>(r) * pitch};
                    const int pad_idx = static_cast<int>(b.pads.size());
                    Pad pad;
                    pad.ref = spec.ref;
                    pad.pin = "R" + std::to_string(r) + "C" + std::to_string(c);
                    pad.net = -1;
                    pad.pos = pos;
                    pad.copper.push_back({0, Shape::circle(pos, pad_dia * 0.5)});
                    b.pads.push_back(std::move(pad));

                    BgaBallSpec ball;
                    ball.pad_index = pad_idx;
                    ball.net_index = -1;
                    ball.row = r;
                    ball.col = c;
                    ball.ring = std::min({r, rows - 1 - r, c, cols - 1 - c});
                    ball.pos = pos;
                    spec.balls.push_back(ball);
                    ++out.total_balls;
                }
            }
            out.bgas.push_back(std::move(spec));
        }
    }

    // 5. Build inter-BGA bus netlist (or single-BGA breakout nets).
    auto add_net_pair = [&](int bga_a, int ball_a, int bga_b, int ball_b, int bus_id) {
        const int ni = static_cast<int>(b.nets.size());
        Net net;
        net.name = "BUS" + std::to_string(bus_id) + "_N" + std::to_string(ni);
        net.width = track_w;
        net.clearance = clearance;
        net.via = 0;
        auto& ba = out.bgas[static_cast<std::size_t>(bga_a)].balls[static_cast<std::size_t>(ball_a)];
        auto& bb = out.bgas[static_cast<std::size_t>(bga_b)].balls[static_cast<std::size_t>(ball_b)];
        net.pads = {ba.pad_index, bb.pad_index};
        b.pads[static_cast<std::size_t>(ba.pad_index)].net = ni;
        b.pads[static_cast<std::size_t>(bb.pad_index)].net = ni;
        ba.net_index = ni;
        bb.net_index = ni;
        ba.bus_group_id = bus_id;
        bb.bus_group_id = bus_id;
        ba.has_target_centroid = true;
        ba.target_centroid = bb.pos;
        bb.has_target_centroid = true;
        bb.target_centroid = ba.pos;
        b.nets.push_back(std::move(net));
    };

    int next_bus_id = 0;
    const int net_cap = cfg.target_nets > 0 ? cfg.target_nets : std::numeric_limits<int>::max();

    if (n_bgas >= 2) {
        // Pair facing halves of horizontally and vertically adjacent BGAs into ordered buses,
        // then pair any remaining unassigned balls across diagonally/cyclically paired BGAs.
        for (int by = 0; by < gy; ++by) {
            for (int bx = 0; bx + 1 < gx; ++bx) {
                const int a = by * gx + bx;
                const int c_bga = by * gx + (bx + 1);
                int in_bus = 0;
                for (int r = 0; r < rows; ++r) {
                    for (int col = cols / 2; col < cols; ++col) {
                        if (static_cast<int>(b.nets.size()) >= net_cap) break;
                        const int ba_idx = r * cols + col;
                        const int bb_idx = r * cols + (cols - 1 - col);
                        if (out.bgas[static_cast<std::size_t>(a)].balls[static_cast<std::size_t>(ba_idx)].net_index >= 0 ||
                            out.bgas[static_cast<std::size_t>(c_bga)].balls[static_cast<std::size_t>(bb_idx)].net_index >= 0) {
                            continue;
                        }
                        add_net_pair(a, ba_idx, c_bga, bb_idx, next_bus_id);
                        if (++in_bus >= bus_width) {
                            in_bus = 0;
                            ++next_bus_id;
                        }
                    }
                }
                if (in_bus > 0) ++next_bus_id;
            }
        }
        for (int by = 0; by + 1 < gy; ++by) {
            for (int bx = 0; bx < gx; ++bx) {
                const int a = by * gx + bx;
                const int c_bga = (by + 1) * gx + bx;
                int in_bus = 0;
                for (int c = 0; c < cols; ++c) {
                    for (int r = rows / 2; r < rows; ++r) {
                        if (static_cast<int>(b.nets.size()) >= net_cap) break;
                        const int ba_idx = r * cols + c;
                        const int bb_idx = (rows - 1 - r) * cols + c;
                        if (out.bgas[static_cast<std::size_t>(a)].balls[static_cast<std::size_t>(ba_idx)].net_index >= 0 ||
                            out.bgas[static_cast<std::size_t>(c_bga)].balls[static_cast<std::size_t>(bb_idx)].net_index >= 0) {
                            continue;
                        }
                        add_net_pair(a, ba_idx, c_bga, bb_idx, next_bus_id);
                        if (++in_bus >= bus_width) {
                            in_bus = 0;
                            ++next_bus_id;
                        }
                    }
                }
                if (in_bus > 0) ++next_bus_id;
            }
        }
        // Pair remaining unassigned balls across distinct BGAs.
        std::vector<std::pair<int, int>> free_balls;
        for (int bi = 0; bi < n_bgas; ++bi) {
            for (std::size_t ki = 0; ki < out.bgas[static_cast<std::size_t>(bi)].balls.size(); ++ki) {
                if (out.bgas[static_cast<std::size_t>(bi)].balls[ki].net_index < 0) {
                    free_balls.push_back({bi, static_cast<int>(ki)});
                }
            }
        }
        const std::size_t half = free_balls.size() / 2;
        int in_bus = 0;
        for (std::size_t i = 0; i < half && static_cast<int>(b.nets.size()) < net_cap; ++i) {
            const auto [ba, ka] = free_balls[i];
            const auto [bb, kb] = free_balls[i + half];
            add_net_pair(ba, ka, bb, kb, next_bus_id);
            if (++in_bus >= bus_width) {
                in_bus = 0;
                ++next_bus_id;
            }
        }
    } else {
        // Single-BGA board: one net per ball (optionally with perimeter breakout landing pads).
        auto& bga0 = out.bgas[0];
        int in_bus = 0;
        for (std::size_t ki = 0; ki < bga0.balls.size() && static_cast<int>(b.nets.size()) < net_cap; ++ki) {
            auto& ball = bga0.balls[ki];
            const int ni = static_cast<int>(b.nets.size());
            Net net;
            net.name = "SIG_" + std::to_string(ni);
            net.width = track_w;
            net.clearance = clearance;
            net.via = 0;
            net.pads.push_back(ball.pad_index);
            b.pads[static_cast<std::size_t>(ball.pad_index)].net = ni;
            ball.net_index = ni;
            ball.bus_group_id = next_bus_id;
            if (cfg.add_perimeter_breakout_pads) {
                // Place a non-overlapping SMD breakout pad on the ball's natural ring layer at
                // its exact boundary exit coordinate (matching BgaEscapeOptions::exit_margin_um = 600).
                const int d_north = rows - 1 - ball.row;
                const int d_south = ball.row;
                const int d_east = cols - 1 - ball.col;
                const int d_west = ball.col;
                const double exit_off = pitch * 0.5 + 600.0;
                Vec2 p_out = ball.pos;
                if (d_north == ball.ring && d_north < d_east && d_north < d_west) {
                    p_out = {ball.pos.x, bga0.bbox_um.y1 + exit_off};
                } else if (d_south == ball.ring && d_south < d_east && d_south < d_west) {
                    p_out = {ball.pos.x, bga0.bbox_um.y0 - exit_off};
                } else if (d_east == ball.ring) {
                    p_out = {bga0.bbox_um.x1 + exit_off, ball.pos.y};
                } else {
                    p_out = {bga0.bbox_um.x0 - exit_off, ball.pos.y};
                }
                const int bp_layer =
                    signal_layers.empty()
                        ? 0
                        : signal_layers[static_cast<std::size_t>(ball.ring) % signal_layers.size()];
                const int bpad_idx = static_cast<int>(b.pads.size());
                Pad bp;
                bp.ref = "J1";
                bp.pin = std::to_string(ni + 1);
                bp.net = ni;
                bp.pos = p_out;
                bp.copper.push_back({bp_layer, Shape::circle(p_out, pad_dia * 0.45)});
                b.pads.push_back(std::move(bp));
                net.pads.push_back(bpad_idx);
                ball.has_target_centroid = true;
                ball.target_centroid = p_out;
            }
            b.nets.push_back(std::move(net));
            if (++in_bus >= bus_width) {
                in_bus = 0;
                ++next_bus_id;
            }
        }
    }
    out.total_nets = static_cast<int>(b.nets.size());

    // 6. Populate matching GAP-LA problem from generated nets and stackup.
    LayerAssignProblem& lp = out.layer_problem;
    lp.board_bbox_um = {0.0, 0.0, total_w, total_h};
    lp.tile_nx = std::max(4, gx * 4);
    lp.tile_ny = std::max(4, gy * 4);
    lp.layers.reserve(static_cast<std::size_t>(n_layers));
    int sig_ord = 0;
    for (int l = 0; l < n_layers; ++l) {
        LayerAssignLayerSpec ls;
        ls.layer_index = l;
        ls.is_plane = is_plane[static_cast<std::size_t>(l)];
        ls.prefer_horizontal = (sig_ord % 2 == 0);
        if (!ls.is_plane) ++sig_ord;
        ls.capacity_per_tile = std::max(4, (rows + cols) / 2);
        // Compute distance to nearest reference plane in the stackup.
        int best_plane_dist = 1;
        if (out.plane_layers > 0) {
            best_plane_dist = n_layers;
            for (int pl = 0; pl < n_layers; ++pl) {
                if (is_plane[static_cast<std::size_t>(pl)]) {
                    best_plane_dist = std::min(best_plane_dist, std::abs(l - pl));
                }
            }
        }
        ls.reference_plane_distance = best_plane_dist;
        lp.layers.push_back(ls);
    }

    lp.nets.reserve(b.nets.size());
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        const Net& net = b.nets[ni];
        LayerAssignNet ln;
        ln.net_index = static_cast<int>(ni);
        for (int pi : net.pads) {
            ln.bbox_um.add(b.pads[static_cast<std::size_t>(pi)].pos);
        }
        const double manhattan_um =
            ln.bbox_um.empty() ? 0.0 : ((ln.bbox_um.x1 - ln.bbox_um.x0) + (ln.bbox_um.y1 - ln.bbox_um.y0));
        ln.wirelength_nm = quantize_nm(manhattan_um);
        ln.bus_group_id = static_cast<int>(ni / static_cast<std::size_t>(bus_width));
        ln.criticality_weight = 1 + static_cast<std::int32_t>(ln.bus_group_id % 4);
        ln.source_layer = 0;
        ln.target_layer = 0;
        lp.nets.push_back(std::move(ln));
    }

    return out;
}

Gpu2BatchCensus analyze_gpu2_batch_census(const BgaCandidateBatch& escape_batch,
                                          const LayerAssignBatch& la_batch,
                                          const SyntheticCarrierBoard& carrier,
                                          std::uint32_t max_candidates_per_chunk) {
    Gpu2BatchCensus c;
    const std::uint32_t chunk_cap = clamp_chunk_limit(max_candidates_per_chunk);
    c.bga_count = carrier.bgas.size();
    c.ball_count = static_cast<std::size_t>(carrier.total_balls);
    c.net_count = static_cast<std::size_t>(carrier.total_nets);
    c.copper_layers = static_cast<int>(carrier.board.layers.size());
    c.signal_layers = carrier.signal_layers;
    c.escape_candidate_count = escape_batch.size();
    c.layer_assign_candidate_count = la_batch.size();
    c.total_candidates = c.escape_candidate_count + c.layer_assign_candidate_count;
    constexpr double kMiB = 1024.0 * 1024.0;
    c.escape_soa_mib = static_cast<double>(escape_batch.soa_bytes()) / kMiB;
    c.layer_assign_soa_mib = static_cast<double>(la_batch.soa_bytes()) / kMiB;
    c.total_soa_mib = c.escape_soa_mib + c.layer_assign_soa_mib;
    c.max_candidates_per_chunk = chunk_cap;
    c.escape_tdr_chunks = c.escape_candidate_count == 0
                              ? 0u
                              : (c.escape_candidate_count + chunk_cap - 1u) / chunk_cap;
    c.layer_assign_tdr_chunks = c.layer_assign_candidate_count == 0
                                    ? 0u
                                    : (c.layer_assign_candidate_count + chunk_cap - 1u) / chunk_cap;
    c.dispatch_threshold = kGpu2MinDispatchCandidates;
    c.escape_crosses_threshold = (c.escape_candidate_count >= c.dispatch_threshold);
    c.layer_assign_crosses_threshold = (c.layer_assign_candidate_count >= c.dispatch_threshold);
    c.crosses_gpu_dispatch_threshold = (c.escape_crosses_threshold || c.layer_assign_crosses_threshold);
    return c;
}

Gpu2BatchCensus estimate_gpu2_batch_census(const CarrierGeneratorConfig& cfg,
                                           std::uint32_t max_candidates_per_chunk) {
    Gpu2BatchCensus c;
    const std::uint32_t chunk_cap = clamp_chunk_limit(max_candidates_per_chunk);
    const std::size_t gx = static_cast<std::size_t>(std::max(1, cfg.bga_grid_x));
    const std::size_t gy = static_cast<std::size_t>(std::max(1, cfg.bga_grid_y));
    const std::size_t rows = static_cast<std::size_t>(std::max(2, cfg.bga_rows));
    const std::size_t cols = static_cast<std::size_t>(std::max(2, cfg.bga_cols));
    const int n_layers = std::clamp(cfg.copper_layers, 2, 64);
    const std::vector<bool> is_plane = make_plane_mask(n_layers, cfg.include_reference_planes);
    int sig_layers = 0;
    for (bool p : is_plane) {
        if (!p) ++sig_layers;
    }

    c.bga_count = gx * gy;
    c.ball_count = c.bga_count * rows * cols;
    const std::size_t natural_nets = (c.bga_count >= 2) ? (c.ball_count / 2) : c.ball_count;
    c.net_count = cfg.target_nets > 0 ? static_cast<std::size_t>(cfg.target_nets) : natural_nets;
    c.copper_layers = n_layers;
    c.signal_layers = sig_layers;

    // Exact per-candidate SoA row sizes (matching BgaCandidateBatch::soa_bytes / LayerAssignBatch::soa_bytes).
    constexpr std::size_t kBgaRowBytes =
        10u * sizeof(std::int32_t) + 3u * sizeof(std::uint8_t) + 3u * sizeof(std::int64_t);
    constexpr std::size_t kLaRowBytes =
        7u * sizeof(std::int32_t) + 1u * sizeof(std::uint8_t) + 1u * sizeof(std::int64_t);

    // Inner layers * 2 diagonal dogbones * 4 sides * 2 channels (primary + adjacent) per ball.
    const std::size_t inner_layers = static_cast<std::size_t>(std::max(0, sig_layers - 1));
    const std::size_t cands_per_ball = inner_layers * 16u + 3u;
    c.escape_candidate_count = c.ball_count * cands_per_ball;
    c.layer_assign_candidate_count = c.net_count * static_cast<std::size_t>(n_layers);
    c.total_candidates = c.escape_candidate_count + c.layer_assign_candidate_count;
    constexpr double kMiB = 1024.0 * 1024.0;
    c.escape_soa_mib = static_cast<double>(c.escape_candidate_count * kBgaRowBytes) / kMiB;
    c.layer_assign_soa_mib = static_cast<double>(c.layer_assign_candidate_count * kLaRowBytes) / kMiB;
    c.total_soa_mib = c.escape_soa_mib + c.layer_assign_soa_mib;
    c.max_candidates_per_chunk = chunk_cap;
    c.escape_tdr_chunks = c.escape_candidate_count == 0
                              ? 0u
                              : (c.escape_candidate_count + chunk_cap - 1u) / chunk_cap;
    c.layer_assign_tdr_chunks = c.layer_assign_candidate_count == 0
                                    ? 0u
                                    : (c.layer_assign_candidate_count + chunk_cap - 1u) / chunk_cap;
    c.dispatch_threshold = kGpu2MinDispatchCandidates;
    c.escape_crosses_threshold = (c.escape_candidate_count >= c.dispatch_threshold);
    c.layer_assign_crosses_threshold = (c.layer_assign_candidate_count >= c.dispatch_threshold);
    c.crosses_gpu_dispatch_threshold = (c.escape_crosses_threshold || c.layer_assign_crosses_threshold);
    return c;
}

}  // namespace kr
