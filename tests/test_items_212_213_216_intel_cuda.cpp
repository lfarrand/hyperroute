// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/gpu_intel_cuda_212_213_216.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/input_sha256.hpp"
#include "exact_raster.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <queue>
#include <stdexcept>

namespace {
using namespace kr::intel_cuda;
namespace ref = kr::raster;
namespace exact = kr::exact;

void check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}
template <class F> void invalid(F f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("invalid input accepted");
}

template <class... T> std::string digest(const std::vector<T>&... outputs) {
    std::string bytes;
    auto add = [&](const auto& v) {
        if (!v.empty()) bytes.append(reinterpret_cast<const char*>(v.data()), v.size() * sizeof(v[0]));
    };
    (add(outputs), ...);
    return kr::input_sha256(bytes);
}

struct Layer {
    Grid grid;
    Word pitch;
    std::vector<Shape> stamps, zones;
    Words seeds;
};
std::vector<Layer> layers() {
    std::vector<Layer> all;
    for (Word l = 0; l < 14; ++l) {
        Grid g = l == 0 ? Grid{13, 9} : l == 1 ? Grid{121, 93} : Grid{304, 288};
        const int step = 125, x = (g.width - 1) * step, y = (g.height - 1) * step;
        // A box of width nx*pitch centred at (nx-1)*pitch/2, likewise y.
        // make_raster_grid at 125 um therefore places centre (0,0) at (0,0).
        Layer a{g, step, {}, {}, Words(g.width * g.height)};
        const int barrier = x / 3 + int(l) * step;
        a.stamps.push_back({Test::Clearance, 125, {{barrier, -step}, {barrier, y + step}}, 125});
        a.stamps.push_back({Test::Clearance, 125, {{x / 2, 0}, {x / 2, 0}}, 0});
        a.zones.push_back({l % 2 ? Test::Ring : Test::Closed, 0, {{0, 0}, {x, 0}, {x, y}, {0, y}}});
        if (l % 3 == 0) a.zones.push_back({Test::Ring, 0, {{x / 2, 10}, {x - 1, y / 2}, {x / 2, y - 1}}});
        if (l >= 2) {
            // Two wide, oblique copper bands across every dense layer.
            const int offset = int(l) * step;
            a.stamps.push_back({Test::Clearance, 250, {{-step, y / 4 + offset}, {x + step, y / 5}}, 3500});
            a.stamps.push_back({Test::Clearance, 250, {{0, y * 4 / 5}, {x, y * 2 / 3 + offset}}, 3500});
        }
        if (l == 1) {
            a.stamps.push_back({Test::Clearance, 1, {{-5, 5}, {x, y}, {-5, 6}}});
            a.stamps.push_back({Test::Clearance, 0, {{0, 0}, {0, 0}}, 5000});
        }
        if (l)
            for (Word j = 0; j < 17; ++j)
                a.seeds[(j * 7919 + l * 101) % a.seeds.size()] = 1;
        all.push_back(std::move(a));
    }
    // Force nonzero high limbs on both sides of the interior distance test.
    all.push_back({{5, 4},
                   100000000,
                   {{Test::Clearance, 100000000, {{-900000000, -900000000}, {900000000, 900000000}}}},
                   {{Test::Closed, 0, {{0, 0}, {400000000, 0}, {400000000, 300000000}, {0, 300000000}}}},
                   Words(20)});
    // Two isolated diagonal cells must not join. Equal sizes select the first.
    all.push_back({{2, 2},
                   1,
                   {{Test::Clearance, 1, {{0, 1}, {0, 1}}}, {Test::Clearance, 1, {{1, 0}, {1, 0}}}},
                   {{Test::Closed, 0, {{0, 0}, {1, 0}, {1, 1}, {0, 1}}}},
                   Words{1, 0, 0, 1}});
    return all;
}

Raster reference(const Layer& layer) {
    ref::Audit audit;
    audit.request_metal = false;
    const ref::Grid g{int(layer.grid.width), int(layer.grid.height), {0, 0}, double(layer.pitch)};
    auto mask = [&](const Shape& s) {
        std::vector<kr::Vec2> points;
        for (auto v : s.vertices)
            points.push_back({double(v.x), double(v.y)});
        const auto shape =
            points.size() == 2 ? kr::Shape::capsule(points[0], points[1], s.radius) : kr::Shape::polygon(points);
        return ref::mask(audit, g, shape, static_cast<ref::Test>(s.test), s.clearance);
    };
    const auto n = layer.seeds.size();
    Raster r;
    r.occupancy.resize(n);
    for (const auto& stamp : layer.stamps) {
        auto m = mask(stamp);
        for (size_t i = 0; i < n; ++i)
            r.occupancy[i] |= m[i];
    }
    for (const auto& zone : layer.zones) {
        auto m = mask(zone);
        if (r.zone.empty())
            r.zone.assign(m.begin(), m.end());
        else
            for (size_t i = 0; i < n; ++i)
                r.zone[i] &= !m[i];
    }
    ref::Mask surviving(n), seeds(layer.seeds.begin(), layer.seeds.end());
    for (size_t i = 0; i < n; ++i)
        surviving[i] = r.zone[i] && !r.occupancy[i];
    auto islands = ref::islands(audit, g.nx, g.ny, surviving);
    r.ids = std::move(islands.ids);
    r.sizes = std::move(islands.sizes);
    r.count = islands.count;
    r.main = islands.main;
    const auto edt = ref::edt(audit, g.nx, g.ny, seeds);
    r.squared.assign(edt.begin(), edt.end());
    return r;
}

Wave frozen() {
    Wave a{};
    a.grid = {65, 49};
    a.layers = 4;
    a.disk = {{-2, 0, 0}, {-1, -1, 1}, {0, -2, 2}, {1, -1, 1}, {2, 0, 0}};
    constexpr int width = 65, height = 49, plane = width * height;
    const int n = plane * a.layers;
    a.goals = {0, Word(n - 1)};
    for (int u = 0; u < n; ++u) {
        const int x = u % width, y = u / width % height, l = u / plane;
        a.counts.push_back(u % 13 == 0 ? 65535 : u % 17 == 3 ? 7 : 0);
        a.cells.push_back(u % 113 == 0  ? 0x1fffffff
                          : u % 83 == 0 ? 0xffffffe
                          : u % 29 == 0 ? 3
                          : u % 31 == 0 ? 4
                                        : 0xfffffff);
        a.rim.push_back((x + 3 * y + l) % 5 < 2);
        // Layer-dependent directional costs, asymmetric edges, a wall and
        // terminal exemptions. Use the destination, including on vias.
        a.row.push_back(a.edges.size());
        if (u == plane + 7) continue; // deliberately unreachable
        auto legal = [&](int v) {
            return v == 0 || v == n - 1 || (v % 37 != 0 && (v % width != 24 || v / width % height == 11));
        };
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
                int v = u + dx + dy * width;
                if ((!dx && !dy) || x + dx < 0 || x + dx >= width || y + dy < 0 || y + dy >= height || !legal(v))
                    continue;
                a.edges.push_back({Word(v), Word((dx && dy ? 14 : 10) + l + (dx < 0 ? 2 : 0))});
            }
        if (u % plane % 5 == 0)
            for (int j = 0; j < int(a.layers); ++j) {
                int v = u % plane + j * plane;
                if (l != j && legal(v)) a.edges.push_back({Word(v), Word(37 + j)});
            }
    }
    a.row.push_back(a.edges.size());
    return a;
}

Tables dijkstra(const Wave& a) {
    const auto n = a.counts.size();
    const int width = a.grid.width, height = a.grid.height;
    Tables t;
    std::vector<std::vector<Edge>> predecessors(n);
    for (Word i = 0; i < n; ++i) {
        for (Word j = a.row[i]; j < a.row[i + 1]; ++j)
            predecessors[a.edges[j].to].push_back({i, a.edges[j].cost});
        const int x = i % width, y = i / width % height;
        Word peak = 0;
        int owner = -1;
        for (auto [dy, left, right] : a.disk) {
            const int yy = y + dy;
            if (yy < 0 || yy >= height || x + left < 0 || x + right >= width) owner = -2;
            if (yy < 0 || yy >= height) continue;
            for (int xx = std::max(0, x + left); xx <= std::min(width - 1, x + right); ++xx) {
                const int k = int(i) + dy * width + xx - x;
                peak = std::max(peak, a.counts[k]);
                int id = a.cells[k] & 0x0fffffff;
                if ((a.cells[k] & (1u << 28)) || id == 0xffffffe)
                    owner = -2;
                else if (id != 0xfffffff) {
                    if (owner == -1) owner = id;
                    if (owner != id) owner = -2;
                }
            }
        }
        t.occupancy.push_back(!a.counts[i] && !a.rim[i] ? 0 : peak);
        t.blocker.push_back(owner);
    }
    using Entry = std::pair<Word, Word>;
    std::priority_queue<Entry, std::vector<Entry>, std::greater<>> q;
    t.distance.assign(n, infinity);
    for (Word g : a.goals) {
        q.emplace(0, g);
        t.distance[g] = 0;
    }
    while (!q.empty()) {
        auto [d, v] = q.top();
        q.pop();
        if (d != t.distance[v]) continue;
        for (auto [u, c] : predecessors[v])
            if (d + c < t.distance[u]) {
                t.distance[u] = d + c;
                q.emplace(d + c, u);
            }
    }
    return t;
}

constexpr int clearance = 10000;
struct Batch {
    std::vector<Segment> query, obstacle;
};
Batch batch() {
    Batch b;
    for (int i = 0; i < 1024; ++i) {
        const int x = (i % 32) * 16000, y = (i / 32) * 16000;
        b.query.push_back({{x - 10000, y}, {x + 45000, y + (i % 5) * 10000}});
        Point p{x, y};
        if (i < 3) p = {0, clearance + i - 1};
        b.obstacle.push_back({p, i % 4 == 3 ? Point{x + 10000, y - 35000} : p});
    }
    return b;
}
bool violation(Segment q, Segment o) {
    auto pt = [](Point p) { return exact::Point{p.x, p.y}; };
    auto a = pt(q.a), b = pt(q.b), c = pt(o.a), d = pt(o.b);
    if (exact::contact(a, b, c, clearance) == exact::Contact::Inside) return true;
    if (c == d) return false;
    return exact::crossing(a, b, c, d) != exact::Crossing::Apart ||
           exact::contact(a, b, d, clearance) == exact::Contact::Inside ||
           exact::contact(c, d, a, clearance) == exact::Contact::Inside ||
           exact::contact(c, d, b, clearance) == exact::Contact::Inside;
}
Words confirm(const Batch& b, const Words* filter = nullptr) {
    Words hits;
    for (auto q : b.query)
        for (auto o : b.obstacle) {
            if ((!filter || filter->at(hits.size())) && violation(q, o))
                hits.push_back(1);
            else
                hits.push_back(0);
        }
    return hits;
}

Matrix strip() {
    Matrix m;
    // Grounded strip with manufactured solution x_i = (i+1)/1024.
    for (int i = 1; i <= 1024; ++i) {
        m.row.push_back(m.column.size());
        double rhs = 0;
        for (int j = std::max(1, i - 1); j <= std::min(1024, i + 1); ++j) {
            m.column.push_back(j - 1);
            m.value.push_back(i == j ? 4.0 : -1.0);
            rhs += m.value.back() * j / 1024;
        }
        m.rhs.push_back(rhs);
    }
    m.row.push_back(m.column.size());
    return m;
}

void negatives(Intel& gpu) {
    invalid([] { Intel empty({}); });
    invalid([&] { gpu.candidates({}, {}, 1); });
    // A partial group and a strict tangent at the extreme of the packed range.
    const Segment line{{-1000000000, 0}, {1000000000, 0}};
    const Segment obstacles[] = {{{1, 2}, {1, 4}}, {{1, 3}, {1, 4}}, {{0, -1}, {0, 1}}};
    check(gpu.candidates({&line, 1}, obstacles, 3) == Words{1, 0, 1}, "partial obstacle group");
    invalid([&] { gpu.raster({1, 1}, 1, {}, {}, Words{1}); });
    invalid([&] { gpu.raster({0, 1}, 1, {}, {}, {}); });
    invalid([&] { gpu.wave(Wave{}, {}); });
    invalid([&] { gpu.solve(Matrix{}); });
    Wave a{{1, 1}, 1, {{0, 0, 0}}, {0}, {0xfffffff}, {0}, {0, 0}, {0}, {}};
    const Region bad{1, 1};
    invalid([&] { gpu.wave(a, {&bad, 1}); });
    a.goals = {1};
    invalid([&] { gpu.wave(a, {}); });
    bool rejected = false;
    try {
        gpu.solve({{0, 2, 4}, {0, 1, 0, 1}, {1, 2, 2, 1}, {1, 1}});
    } catch (const std::runtime_error&) {
        rejected = true;
    }
    check(rejected, "divergent Jacobi solve accepted");
}

template <class F> double ms(F f) {
    auto start = std::chrono::steady_clock::now();
    f();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void exercise(Intel& gpu, bool timings) {
    const auto layers_in = layers();
    const auto wave = frozen();
    const auto pairs = batch();
    const auto m = strip();
    const Word n = wave.counts.size();
    const Region full{0, n};
    const Region dirty[] = {{41, 127}, {n - 17, 17}, {3000, 1024}};
    std::vector<Raster> cpu;
    Tables tables;
    Words hits;
    std::array<std::string, 5> initial;
    size_t cells = 0;
    for (const auto& l : layers_in)
        cells += l.seeds.size();
    check(cells >= 1000000 && pairs.query.size() * pairs.obstacle.size() >= 1000000, "fixture too small");
    for (int round = 0; round <= 5; ++round) {
        std::array<double, 7> times{};
        const bool baseline = timings || !round;
        if (baseline)
            times[0] = ms([&] {
                cpu.clear();
                for (const auto& l : layers_in)
                    cpu.push_back(reference(l));
            });
        std::vector<Raster> live;
        gpu.poison(0xdeadbeefu + round);
        times[1] = ms([&] {
            for (const auto& l : layers_in)
                live.push_back(gpu.raster(l.grid, l.pitch, l.stamps, l.zones, l.seeds));
        });
        std::string rasters;
        for (size_t i = 0; i < live.size(); ++i) {
            const auto& r = live[i];
            check(r.occupancy == cpu[i].occupancy, "occupancy");
            if (i >= 2 && i < 14)
                check(std::count(r.occupancy.begin(), r.occupancy.end(), 1u) > 35000, "copper density");
            check(r.zone == cpu[i].zone, "zone");
            check(r.ids == cpu[i].ids, "island IDs");
            check(r.squared == cpu[i].squared, "EDT");
            check(r == cpu[i], "island metadata");
            rasters += digest(r.occupancy, r.zone, r.ids, r.sizes, std::vector<int>{r.count, r.main}, r.squared);
        }
        if (baseline) times[2] = ms([&] { tables = dijkstra(wave); });
        Tables result;
        times[3] = ms([&] { result = gpu.wave(wave, {&full, 1}); });
        for (Word j = 0; j < n; ++j)
            check(result.distance.at(j) <= tables.distance[j], "inadmissible distance");
        check(tables.distance.at(65 * 49 + 7) == infinity && result == tables, "wave or Dijkstra mismatch");
        auto part = gpu.wave(wave, dirty);
        size_t at = 0;
        for (auto [first, count] : dirty)
            for (Word j = first; j < first + count; ++j, ++at) {
                check(part.occupancy.at(at) == tables.occupancy[j] && part.blocker.at(at) == tables.blocker[j] &&
                          part.distance.at(at) == tables.distance[j],
                      "dirty readback");
            }
        check(at == part.distance.size() && at == part.occupancy.size() && at == part.blocker.size(),
              "extra readback");
        if (baseline) times[4] = ms([&] { hits = confirm(pairs); });
        Words mask, retained;
        times[5] = ms([&] {
            mask = gpu.candidates(pairs.query, pairs.obstacle, clearance);
            retained = confirm(pairs, &mask);
        });
        check(hits == retained, "missed violation");
        for (int i = 0; i < 3; ++i)
            check(mask[i] == Word(i == 0) && hits[i] == Word(i == 0), "clearance +/-1 nm");
        Solution s{};
        times[6] = ms([&] { s = gpu.solve(m); });
        check(s.refusal == Refusal::shaderFloat64_unsupported && s.relative_residual < 1e-12, "FP64 fallback");
        double norm = 0, residual = 0;
        for (size_t i = 0; i < m.rhs.size(); ++i) {
            double ax = 0;
            for (Word j = m.row[i]; j < m.row[i + 1]; ++j)
                ax += m.value[j] * s.cpu_fp64.at(m.column[j]);
            norm += m.rhs[i] * m.rhs[i];
            residual += (ax - m.rhs[i]) * (ax - m.rhs[i]);
            check(std::abs(s.cpu_fp64.at(i) - (i + 1) / 1024.0) < 1e-12, "analytic strip");
        }
        const double relative = std::sqrt(residual / norm);
        check(relative < 1e-12, "independent residual");
        const std::array hashes{kr::input_sha256(rasters), digest(result.occupancy, result.blocker),
                                digest(result.distance), digest(mask), digest(s.cpu_fp64)};
        if (!round) {
            initial = hashes;
            std::cout << "cells " << cells << " wave " << n << " dirty " << at << " pairs " << hits.size()
                      << " candidates " << std::count(mask.begin(), mask.end(), 1u) << " violations "
                      << std::count(hits.begin(), hits.end(), 1u) << " residual " << std::setprecision(17)
                      << relative << '\n';
        }
        check(initial == hashes, "repeatability");
        std::cout << "round " << round;
        for (double t : times)
            std::cout << " " << std::fixed << std::setprecision(6) << t;
        for (const auto& hash : hashes)
            std::cout << " " << hash;
        std::cout << std::endl;
    }
}
} // namespace

int main(int argc, char** argv) try {
    check(argc == 2 || (argc == 3 && std::string_view(argv[2]) == "--timings"), "check kernel.spv [--timings]");
    std::ifstream file(argv[1], std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    check(size > 0 && size % 4 == 0, "missing or truncated shader");
    Words code(size / 4);
    file.seekg(0);
    check(bool(file.read(reinterpret_cast<char*>(code.data()), size)), "read shader");
    Intel gpu(code);
    std::cout << gpu.name() << " shaderFloat64=" << gpu.float64() << std::endl;
    check(gpu.name().find("ADL-N") != std::string::npos && !gpu.float64(), "expected ADL-N refusal");
    negatives(gpu);
    exercise(gpu, argc == 3);
    std::cout << "PASS\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
