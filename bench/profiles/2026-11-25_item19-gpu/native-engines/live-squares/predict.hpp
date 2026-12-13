// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "device.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <unordered_map>
#include <vector>

namespace live_squares {

struct Engine {
    Device device;
    bool audit, clock;
    Engine() : audit(std::getenv("HR_SQUARE_AUDIT") != nullptr),
               clock(std::getenv("HR_SQUARE_CLOCK") != nullptr) {
        if (!square_open(&device)) throw std::runtime_error("live-square device initialization failed");
    }
    ~Engine() { square_close(&device); }
    Engine(const Engine&) = delete;
};

inline Engine& engine() {
    static thread_local Engine instance;
    return instance;
}

struct Square { int layer, x, y; };
struct Bounds { int x0, y0, x1, y1; };

class Predictor {
    enum class State { pending, submitted, ready };
    struct Tile {
        Square origin;
        State state = State::pending;
        std::array<Word,16> result{};
    };
    struct Output { Tile* tile; Square square; };
    struct Submission {
        unsigned issued_at, count;
        std::array<float,3> device_ms;
        long long pack_ns, enqueue_ns, last_pending_ns, observed_ns;
    };

    Engine& gpu_;
    Bounds window_;
    unsigned build_, net_, hard_;
    float pressure_;
    int sx_, sy_;
    std::unordered_map<std::size_t,Tile> tiles_;
    std::deque<Tile*> pending_;
    std::vector<Output> flight_;
    std::vector<Submission> submissions_;
    long long submit_origin_{}, poll_ns_{};
    unsigned requests_{}, first_{}, queued_{}, late_{}, hits_{}, checked_{}, polls_{};
    std::uint64_t digest_ = 14695981039346656037ull;

    long long now() const {
        if (!gpu_.clock) return 0;
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    static unsigned offset(const Square& s) { return 4 * (s.y & 3) + (s.x & 3); }
    Bounds clip(const Square& s) const {
        return {std::max(window_.x0,4*s.x),std::max(window_.y0,4*s.y),
                std::min(window_.x1,4*s.x+3),std::min(window_.y1,4*s.y+3)};
    }
    void collect() {
        submissions_.back().observed_ns = now() - submit_origin_;
        if (gpu_.clock && !square_times(&gpu_.device,submissions_.back().device_ms.data()))
            throw std::runtime_error("square timing events unavailable");
        for (std::size_t i=0; i<flight_.size(); ++i) {
            auto& out = flight_[i];
            out.tile->result[offset(out.square)] = gpu_.device.outputs[i];
            out.tile->state = State::ready;
        }
        flight_.clear();
    }
    template<class Pack>
    void submit(Pack& pack) {
        const long long start = now();
        for (int i=0; i<16; ++i) {
            Tile* tile = pending_.front();
            pending_.pop_front();
            tile->state = State::submitted;
            const auto origin = tile->origin;
            for (int dy=0; dy<4; ++dy) {
                for (int dx=0; dx<4; ++dx) {
                    const Square s{origin.layer,origin.x+dx,origin.y+dy};
                    const auto b = clip(s);
                    if (b.x0 > b.x1 || b.y0 > b.y1) continue;
                    pack(gpu_.device.inputs[flight_.size()],s,b);
                    flight_.push_back({tile,s});
                }
            }
        }
        const unsigned count = static_cast<unsigned>(flight_.size());
        submit_origin_ = now();
        if (!square_submit(&gpu_.device,count,net_,hard_,pressure_)) throw std::runtime_error("square submission failed");
        submissions_.push_back({requests_,count,{},submit_origin_-start,now()-submit_origin_,0,0});
    }

public:
    Predictor(unsigned build, Bounds window, int sx, int sy, unsigned net, bool hard, float pressure)
        : gpu_(engine()), window_(window), build_(build), net_(net), hard_(hard), pressure_(pressure), sx_(sx), sy_(sy) {
        flight_.reserve(capacity);
    }
    template<class Pack, class Scalar>
    float request(Square s, Pack& pack, Scalar&& scalar) {
        ++requests_;
        if (!flight_.empty() && (requests_ & 15u)==0) {
            ++polls_;
            const long long poll_start = now();
            int state = square_poll(&gpu_.device);
            poll_ns_ += now() - poll_start;
            if (state < 0) throw std::runtime_error("square device failed");
            if (state == 1) collect();
            else submissions_.back().last_pending_ns = poll_start-submit_origin_;
        }
        const Square origin{s.layer,s.x & ~3,s.y & ~3};
        const std::size_t key = (static_cast<std::size_t>(s.layer)*sy_+origin.y)*sx_+origin.x;
        auto [it,inserted] = tiles_.try_emplace(key,Tile{origin});
        auto& tile = it->second;
        float value;
        if (tile.state == State::ready) {
            ++hits_;
            value = std::bit_cast<float>(tile.result[offset(s)]);
        } else {
            if (inserted) {
                ++first_;
#ifdef HR_SQUARE_NEWEST_FIRST
                pending_.push_front(&tile);
#else
                pending_.push_back(&tile);
#endif
            } else if (tile.state == State::submitted) ++late_;
            else ++queued_;
            value = scalar();
        }
        if (gpu_.audit) {
            for (Word word : {Word(s.layer),Word(s.x),Word(s.y),std::bit_cast<Word>(value)}) {
                digest_ ^= word;
                digest_ *= 1099511628211ull;
            }
        }
        if (flight_.empty() && pending_.size() >= 16) submit(pack);
        return value;
    }
    template<class Oracle>
    void finish(Oracle&& oracle) {
        if (!flight_.empty()) {
            if (!square_wait(&gpu_.device)) throw std::runtime_error("square drain failed");
            collect();
        }
        // Audit every predicted square, including those the frontier never reached.
        // Defer this until after the search to keep audit work outside the polling loop.
        if (gpu_.audit) for (const auto& item : tiles_) {
            const auto& tile = item.second;
            if (tile.state != State::ready) continue;
            for (int dy=0; dy<4; ++dy) for (int dx=0; dx<4; ++dx) {
                Square s{tile.origin.layer,tile.origin.x+dx,tile.origin.y+dy};
                const auto b = clip(s);
                if (b.x0 > b.x1 || b.y0 > b.y1) continue;
                if (std::bit_cast<Word>(oracle(s,b)) != tile.result[offset(s)])
                    throw std::runtime_error("predicted square differs from scalar");
                ++checked_;
            }
        }
        std::fprintf(stderr,"square_build %u %u %u %u %u %u %zu %u %u %llu\n",build_,requests_,first_,queued_,late_,
                     hits_,pending_.size(),polls_,checked_,static_cast<unsigned long long>(digest_));
        if (gpu_.clock) std::fprintf(stderr,"square_poll %u %u %lld\n",build_,polls_,poll_ns_);
        for (const auto& s : submissions_) {
            std::fprintf(stderr,"square_submit %u %u %u %lld %lld %lld %lld\n",build_,s.issued_at,s.count,
                         s.pack_ns,s.enqueue_ns,s.last_pending_ns,s.observed_ns);
            if (gpu_.clock) std::fprintf(stderr,"square_device %u %u %.9g %.9g %.9g\n",build_,s.issued_at,
                                         s.device_ms[0],s.device_ms[1],s.device_ms[2]);
        }
    }
};
}
