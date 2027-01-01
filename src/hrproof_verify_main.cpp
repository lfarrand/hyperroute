// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
// Standalone hrproof versions 1 and 2. This file and hrproof_wide.hpp need only C++20.
#include "hrproof_wide.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using I = std::int64_t;
using Word = std::uint32_t;
using kr::hrproof::wide::product;
using std::size_t;
using std::string;
using std::string_view;
template<size_t N> using Row = std::array<I, N>;
constexpr I limit = 500'000'000;

void check(bool ok, const string& error) {
    if (!ok) throw std::runtime_error(error);
}

// FIPS 180-4. The file size limit also bounds the length in bits.
string digest(string_view bytes) {
    constexpr Word constants[] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
        0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
        0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
        0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
        0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
        0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
        0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
        0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };
    std::array<Word, 8> state{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                              0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::vector<unsigned char> data(bytes.begin(), bytes.end());
    data.push_back(128);
    while (data.size() % 64 != 56) data.push_back(0);
    const std::uint64_t bits = 8 * bytes.size();
    for (int i = 56; i >= 0; i -= 8) data.push_back(static_cast<unsigned char>(bits >> i));
    for (size_t block = 0; block < data.size(); block += 64) {
        Word w[64]{};
        for (size_t i = 0; i < 64; ++i) w[i / 4] = (w[i / 4] << 8) | data[block + i];
        for (size_t i = 16; i < 64; ++i) {
            const Word x = w[i - 15], y = w[i - 2];
            w[i] = w[i - 16] + (std::rotr(x, 7) ^ std::rotr(x, 18) ^ (x >> 3)) +
                   w[i - 7] + (std::rotr(y, 17) ^ std::rotr(y, 19) ^ (y >> 10));
        }
        auto [a, b, c, d, e, f, g, h] = state;
        for (size_t i = 0; i < 64; ++i) {
            const Word t = h + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) +
                           ((e & f) ^ (~e & g)) + constants[i] + w[i];
            const Word u = (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) +
                           ((a & b) ^ (a & c) ^ (b & c));
            h = g; g = f; f = e; e = d + t;
            d = c; c = b; b = a; a = t + u;
        }
        const Word add[]{a, b, c, d, e, f, g, h};
        for (size_t i = 0; i < 8; ++i) state[i] += add[i];
    }
    string hex;
    for (Word w : state)
        for (int i = 28; i >= 0; i -= 4) hex += "0123456789abcdef"[(w >> i) & 15];
    return hex;
}

// The grammar accepts only the schema below. No whitespace, escapes or optional fields.
struct Reader {
    string_view rest;

    void take(string_view token) {
        check(rest.starts_with(token), "Expected " + string(token));
        rest.remove_prefix(token.size());
    }

    I number() {
        I value{};
        const auto [end, error] = std::from_chars(rest.data(), rest.data() + rest.size(), value);
        check(error == std::errc{} && !rest.starts_with("-0") &&
              !(rest.starts_with('0') && end != rest.data() + 1), "Invalid canonical integer");
        rest.remove_prefix(static_cast<size_t>(end - rest.data()));
        return value;
    }

    string name(std::set<string>& ids) {
        take("\"");
        const auto len = rest.find('"');
        check(len >= 1 && len <= 64, "Invalid name length");
        const string id(rest.substr(0, len));
        check(id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.+-") ==
              string::npos && ids.insert(id).second, "Invalid or duplicate name");
        rest.remove_prefix(len + 1);
        return id;
    }

    template<size_t N> Row<N> row() {
        Row<N> values{};
        for (size_t i = 0; i < N; ++i) {
            take(i ? "," : "[");
            values[i] = number();
        }
        take("]");
        return values;
    }

    template<class Read> auto list(size_t max, Read read) {
        std::vector<decltype(read())> values;
        take("[");
        while (!rest.starts_with(']')) {
            check(values.size() < max, "Too many entries");
            if (!values.empty()) take(",");
            values.push_back(read());
        }
        take("]");
        return values;
    }
};

struct Part { string name; I a, b, closed; };
struct Pad { size_t net; Row<3> lo, hi; };
struct Board {
    I width, height, thickness;
    std::vector<Row<4>> cores, envelopes;
    std::vector<Pad> pads;
};

bool disjoint(Row<4> p, Row<4> q) {
    return p[2] < q[0] || q[2] < p[0] || p[3] < q[1] || q[3] < p[1];
}

Board geometry(Row<4> size, Row<4> t, const std::vector<Row<4>>& slots,
               const std::vector<Row<6>>& copper, size_t count) {
    for (I n : size) check(n > 0 && n <= limit, "Board dimension or minimum slot width out of range");
    for (I n : t) check(n >= 0 && n <= limit, "Tolerance out of range");
    Board board{size[0], size[1], size[2], {}, {}, {}};
    const auto expand = [&](Row<4> r, I m) -> Row<4> {
        check(r[0] > m && r[1] > m && r[2] > r[0] && r[3] > r[1] &&
              r[2] < size[0] - m && r[3] < size[1] - m, "Rectangle outside board or invalid");
        return {r[0] - m, r[1] - m, r[2] + m, r[3] + m};
    };
    for (auto s : slots) {
        const auto box = expand(s, t[3]);
        for (const auto& other : board.envelopes) check(disjoint(box, other), "Slot envelopes intersect");
        board.envelopes.push_back(box);
        for (size_t k = 0; k < 2; ++k) {
            s[k] += t[3];
            s[k + 2] -= t[3];
            check(s[k + 2] - s[k] >= size[3], "Insufficient slot width after milling");
        }
        board.cores.push_back(s);
    }
    std::set<I> used;
    for (auto [net, x, y, u, v, z] : copper) {
        check(net >= 0 && net < static_cast<I>(count) && (z == 0 || z == size[2]), "Invalid pad net or face");
        used.insert(net);
        const auto r = expand({x, y, u, v}, t[0] + t[1] + t[2]);
        for (const auto& s : board.envelopes) check(disjoint(r, s), "Copper at slot envelope");
        board.pads.push_back({static_cast<size_t>(net), {r[0], r[1], z}, {r[2], r[3], z}});
    }
    check(used.size() == count, "Domain without copper");
    return board;
}

I sq(I n) { return n * n; }

I wall_distance(const Board& board, const Pad& pad) {
    I result = std::min({pad.lo[0], pad.lo[1], board.width - pad.hi[0], board.height - pad.hi[1]});
    for (const auto& box : board.envelopes) {
        I d = 0;
        for (size_t k = 0; k < 2; ++k)
            d = std::max({d, box[k] - pad.hi[k], pad.lo[k] - box[k + 2]});
        result = std::min(result, d);
    }
    return result;
}

// The normal points from A to B. Check both support planes on the expanded boxes.
// The midpoint plane uses twice its offset to keep half-nanometer values exact.
void witness(const Board& board, const Pad& a, const Pad& b, const Row<20>& w, const string& where) {
    I norm = 0, upper = 0, lower = 0;
    for (size_t k = 0; k < 3; ++k) {
        const I p = w[2 + k], q = w[5 + k], n = w[8 + k];
        check(p >= a.lo[k] && p <= a.hi[k] && q >= b.lo[k] && q <= b.hi[k],
              where + "coordinate outside expanded copper");
        check(n == q - p, where + "incorrect plane normal");
        if (!n) check(p == std::max(a.lo[k], b.lo[k]), where + "noncanonical coordinate");
        norm += sq(n);
        upper += n * (n < 0 ? a.lo[k] : a.hi[k]);
        lower += n * (n < 0 ? b.hi[k] : b.lo[k]);
    }
    check(norm > 0 && lower - upper == norm && w[11] == upper + lower,
          where + "invalid separation plane");
    const I air = w[12], mode = w[13], slope = w[14], ramp = w[15];
    const I divisor = w[16], start = w[17], end = w[18], surface = w[19];
    check(air > 0 && air <= 2 * limit && sq(air) <= norm && sq(air + 1) > norm,
          where + "incorrect clearance");
    check(surface >= air && surface <= 3 * limit && divisor > 0 &&
          slope >= -limit && slope <= limit && ramp >= 0 && ramp <= limit,
          where + "invalid potential range");

    // Reconstruct the maximum squared numerator of the gradient on every piece.
    // Test the norm before the canonical form to identify excess slope.
    const I gradient = mode == 0 ? norm : mode == 1 ? 1 : sq(slope) + sq(ramp);
    check(gradient <= divisor, where + "potential gradient exceeds one");
    check(gradient == divisor, where + "incorrect potential divisor");
    I selected = 0, expected_start = upper, expected_end = lower;
    I expected_slope = 0, expected_ramp = 0;
    I best = norm;
    // The global affine field is valid on every face. The wall field is
    // continuous because the distance to the wall envelope is zero at each rim.
    if (a.lo[2] != b.lo[2]) {
        const I front = -wall_distance(board, a);
        const I back = board.thickness + wall_distance(board, b);
        if (sq(back - front) > best) {
            best = sq(back - front);
            selected = 1;
            expected_start = front;
            expected_end = back;
        }
    }
    // A guaranteed hole separates the two signs of the tent function.
    // On the rest of the board the tent is zero or its slope is +1 or -1.
    // A vertical wall inherits the same field on its full height.
    I index = 2;
    for (const auto& core : board.cores) {
        for (size_t k = 0; k < 2; ++k, ++index) {
            const bool positive = a.hi[k] < core[k] && b.lo[k] > core[k + 2];
            if (!positive && !(a.lo[k] > core[k + 2] && b.hi[k] < core[k])) continue;
            const size_t h = 1 - k;
            const auto tent = [&](const Pad& pad) {
                return std::max(I{0}, std::min(pad.lo[h] - core[h], core[h + 2] - pad.hi[h]));
            };
            const I left = positive ? a.hi[k] : a.lo[k];
            const I right = positive ? b.lo[k] : b.hi[k];
            const I m = right - left, r = tent(a) + tent(b);
            const I candidate = sq(m) + sq(r);
            // Compare the squared bounds before any integer truncation.
            if (candidate > best) {
                selected = index;
                best = candidate;
                expected_slope = m;
                expected_ramp = r;
                expected_start = m * left - r * tent(a);
                expected_end = m * right + r * tent(b);
            }
        }
    }
    check(mode == selected && slope == expected_slope && ramp == expected_ramp,
          where + "incorrect potential coefficients");
    check(start == expected_start && end == expected_end, where + "incorrect terminal potential");
    const auto delta2 = product(end - start, end - start);
    check(!(delta2 < product(sq(surface), divisor)) && delta2 < product(sq(surface + 1), divisor),
          where + "terminal potential margin mismatch");
}

using Matrix = std::vector<std::vector<I>>;

// Dijkstra includes paths through all other conductors. A closed link costs zero.
std::vector<I> distances(const Matrix& edges, size_t source) {
    auto d = edges[source];
    std::vector<bool> done(d.size());
    for (size_t step = 0; step < d.size(); ++step) {
        size_t next = d.size();
        for (size_t i = 0; i < d.size(); ++i)
            if (!done[i] && (next == d.size() || d[i] < d[next])) next = i;
        done[next] = true;
        for (size_t i = 0; i < d.size(); ++i) d[i] = std::min(d[i], d[next] + edges[next][i]);
    }
    return d;
}

// Version 2. Each term gives an upper bound on a projection of the event origin.
// Check each term against the solid and the reflected event before summation.
void spatial_term(const Row<10>& c, const Row<5>& event, const Row<6>& term, Row<3>& balance, I& total) {
    using kr::hrproof::wide::radial;
    const auto [index, x, y, z, copper, damage] = term;
    for (size_t i = 0; i < 3; ++i) {
        const I n = term[i + 1];
        check(n >= -1'000'000 && n <= 1'000'000, "Invalid spatial normal");
        balance[i] += n;
    }
    const I xy = sq(x) + sq(y);
    I upper = z * (z < 0 ? c[8] : c[9]);
    if (c[2]) {
        upper += std::max(x*c[3], x*c[5]) + std::max(y*c[4], y*c[6]);
    } else {
        upper += radial(c[7], xy) + std::max(x*c[3] + y*c[4], x*c[5] + y*c[6]);
    }
    check(upper == copper, "Incorrect copper projection");
    const auto [type, r, a, b, d] = event;
    I reach;
    if (type == 0) {
        reach = radial(r, xy + sq(z));
    } else if (type == 1) {
        reach = radial(r, xy) - std::min<I>(0, d*z);
    } else {
        const I axial = -(a*x + b*y + d*z);
        reach = std::max<I>(0, axial + radial(r, xy + sq(z), axial, sq(a) + sq(b) + sq(d)));
    }
    check(reach == damage, "Incorrect event projection");
    total += upper + reach;
}

void spatial(Reader& r) {
    r.take(R"({"channels":)");
    std::set<I> nets;
    const auto channels = r.list(32, [&] {
        auto members = r.list(64, [&] {
            const I id = r.number();
            check(id >= 0 && id <= 2'147'483'647 && nets.insert(id).second, "Invalid channel net");
            return id;
        });
        check(!members.empty(), "Empty channel");
        return members;
    });
    r.take(R"(,"copper":)");
    std::vector<std::vector<size_t>> shapes(channels.size());
    size_t index = 0;
    const auto copper = r.list(4096, [&] {
        const auto c = r.row<10>();
        check(c[0] >= 0 && c[0] < static_cast<I>(channels.size()), "Invalid copper channel");
        const auto id = static_cast<size_t>(c[0]);
        const auto& members = channels[id];
        check(std::find(members.begin(), members.end(), c[1]) != members.end(), "Unassigned net");
        nets.erase(c[1]);
        for (size_t i = 3; i < c.size(); ++i)
            check(c[i] >= -limit && c[i] <= limit, "Invalid solid coordinate");
        check(c[8] >= 0 && c[9] >= c[8] &&
              ((c[2] == 0 && c[7] > 0) || (c[2] == 1 && c[7] == 0 && c[3] <= c[5] && c[4] <= c[6])),
              "Invalid solid");
        shapes[id].push_back(index++);
        return c;
    });
    check(nets.empty(), "Missing channel copper");
    r.take(R"(,"event":)");
    const auto event = r.row<5>();
    const auto [type, radius, a, b, c] = event;
    for (I x : event) check(x >= -limit && x <= limit, "Invalid volume dimension");
    check(radius > 0 && ((type == 0 && !a && !b && !c) ||
          (type == 1 && !a && !b && c > 0) || (type == 2 && (a || b || c))), "Invalid volume");
    r.take(R"(,"max_hits":)");
    const I k = r.number();
    check(k > 0 && k < static_cast<I>(channels.size()), "Invalid hit limit");
    r.take(R"(,"version":2,"witnesses":[)");
    // Enumerate all tuples independently. Consume exactly one witness for each tuple.
    std::vector<size_t> tuple;
    size_t terms = 0;
    auto verify_tuple = [&](auto& self, size_t first, size_t need) -> void {
        if (need) {
            for (size_t i = first; i + need <= shapes.size(); ++i) {
                for (size_t item : shapes[i]) {
                    tuple.push_back(item);
                    self(self, i + 1, need - 1);
                    tuple.pop_back();
                }
            }
            return;
        }
        r.take(terms ? ",[" : "[");
        terms += tuple.size();
        check(terms <= 32'768, "Too many spatial terms");
        Row<3> balance{};
        I total = 0;
        for (size_t i = 0; i < tuple.size(); ++i) {
            if (i) r.take(",");
            const auto term = r.row<6>();
            check(term[0] == static_cast<I>(tuple[i]), "Wrong spatial witness index");
            spatial_term(copper[tuple[i]], event, term, balance, total);
        }
        r.take("]");
        check(balance == Row<3>{} && total < 0, "No strict spatial separation");
    };
    verify_tuple(verify_tuple, 0, static_cast<size_t>(k + 1));
    r.take("]}");
    check(r.rest.empty(), "Trailing spatial data");
}

int verify(string_view file) {
    constexpr string_view prefix = R"({"proof":)";
    constexpr string_view marker = R"(,"sha256":")";
    constexpr size_t suffix = marker.size() + 64 + 2;
    check(file.size() > prefix.size() + suffix && file.starts_with(prefix) && file.ends_with("\"}") &&
          file.substr(file.size() - suffix).starts_with(marker), "Invalid certificate envelope");
    const auto payload = file.substr(prefix.size(), file.size() - prefix.size() - suffix);
    check(digest(payload) == file.substr(file.size() - 66, 64), "SHA-256 mismatch");
    Reader r{payload};
    if (payload.starts_with(R"({"channels":)")) {
        spatial(r);
        return 2;
    }
    r.take(R"({"barriers":)");
    const auto rules = r.list(32, [&] { return r.row<4>(); });
    r.take(R"(,"board":)");
    const auto size = r.row<4>();
    r.take(R"(,"cases":)");
    const auto cases = r.list(65, [&] { return r.list(32, [&] { return r.row<2>(); }); });
    r.take(R"(,"components":)");
    std::set<string> ids;
    const auto parts = r.list(32, [&] {
        r.take("[");
        const auto id = r.name(ids);
        r.take(",");
        const I a = r.number();
        r.take(",");
        const I b = r.number();
        r.take(",");
        const I closed = r.number();
        r.take("]");
        return Part{id, a, b, closed};
    });
    r.take(R"(,"copper":)");
    const auto copper = r.list(64, [&] { return r.row<6>(); });
    r.take(R"(,"nets":)");
    ids.clear();
    const auto nets = r.list(32, [&] { return r.name(ids); });
    r.take(R"(,"pairs":)");
    const auto pairs = r.list(2016, [&] { return r.row<20>(); });
    r.take(R"(,"slots":)");
    const auto slots = r.list(16, [&] { return r.row<4>(); });
    r.take(R"(,"tolerance":)");
    const auto tolerance = r.row<4>();
    r.take(R"(,"version":1})");
    check(r.rest.empty(), "Trailing proof data");

    const auto count = nets.size();
    check(count >= 2 && !rules.empty(), "Missing nets or barriers");
    const auto valid = [count](I a, I b) {
        return a >= 0 && b >= 0 && a != b && std::max(a, b) < static_cast<I>(count);
    };
    for (auto [a, b, c, s] : rules)
        check(valid(a, b) && c > 0 && c <= limit && s > 0 && s <= limit, "Invalid barrier");
    for (const auto& p : parts)
        check(valid(p.a, p.b) && (p.closed == 0 || p.closed == 1), "Invalid component " + p.name);
    const Board board = geometry(size, tolerance, slots, copper, count);
    Matrix air(count, std::vector<I>(count, 2'000'000'000));
    for (size_t i = 0; i < count; ++i) air[i][i] = 0;
    Matrix surface = air;
    size_t cursor = 0;
    for (size_t i = 0; i < copper.size(); ++i) {
        for (size_t j = i + 1; j < copper.size(); ++j) {
            const auto a = board.pads[i].net, b = board.pads[j].net;
            if (a == b) continue;
            const string where = "Pair " + std::to_string(i) + "/" + std::to_string(j) + " ";
            check(cursor < pairs.size(), where + "missing witness");
            const auto& w = pairs[cursor++];
            check(w[0] == static_cast<I>(i) && w[1] == static_cast<I>(j), where + "wrong indices");
            witness(board, board.pads[i], board.pads[j], w, where);
            air[a][b] = air[b][a] = std::min(air[a][b], w[12]);
            surface[a][b] = surface[b][a] = std::min(surface[a][b], w[19]);
        }
    }
    check(cursor == pairs.size(), "Extra pair witness");
    check(cases.size() == 1 + 2 * parts.size(), "Missing or extra fault case");
    for (size_t id = 0; id < cases.size(); ++id) {
        Matrix x = air, y = surface;
        string label = "normal";
        for (size_t i = 0; i < parts.size(); ++i) {
            const auto& p = parts[i];
            bool closed = p.closed != 0;
            if (id && (id - 1) / 2 == i) {
                closed = id % 2 == 0;
                label = p.name + (closed ? " short" : " open");
            }
            if (!closed) continue;
            const auto a = static_cast<size_t>(p.a), b = static_cast<size_t>(p.b);
            x[a][b] = x[b][a] = y[a][b] = y[b][a] = 0;
        }
        check(cases[id].size() == rules.size(), label + " incomplete barrier list");
        for (size_t k = 0; k < rules.size(); ++k) {
            const auto a = static_cast<size_t>(rules[k][0]), b = static_cast<size_t>(rules[k][1]);
            const auto c = distances(x, a)[b], s = distances(y, a)[b];
            const auto where = label + " " + nets[a] + "/" + nets[b];
            check(c > 0, where + " domains merge");
            check(c >= rules[k][2], where + " clearance below limit");
            check(s >= rules[k][3], where + " creepage below limit");
            check(cases[id][k] == Row<2>{c, s}, where + " incorrect barrier witness");
        }
    }
    return 1;
}

} // namespace

int main(int argc, char** argv) {
    try {
        check(argc == 2, "Usage: hrproof-verify FILE.hrproof");
        std::ifstream input(argv[1], std::ios::binary);
        check(input.is_open(), "Cannot open certificate");
        constexpr std::streamsize max_bytes = 1 << 20;
        string file(static_cast<size_t>(max_bytes + 1), '\0');
        input.read(file.data(), max_bytes + 1);
        check(input.gcount() <= max_bytes, "Certificate exceeds 1 MiB");
        check(input.eof() && !input.bad(), "Cannot read certificate");
        file.resize(static_cast<size_t>(input.gcount()));
        const int version = verify(file);
        std::cout << "Valid hrproof " << version << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "hrproof-verify: " << e.what() << '\n';
        return 1;
    }
}
