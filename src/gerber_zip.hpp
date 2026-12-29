// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

// Read one classic ZIP in memory. Never use an entry name as a disk path.
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace kr::gerber_zip {

inline constexpr unsigned max_files = 256;
inline constexpr unsigned max_archive = 16u << 20;
inline constexpr unsigned max_total = 32u << 20;
inline constexpr unsigned max_file = 8u << 20;

struct Error : std::invalid_argument {
    enum class Kind { Corrupt, Encrypted, Unsupported, Path, Limit };
    Kind kind;
    Error(Kind k, const char* message) : std::invalid_argument(message), kind(k) {}
};

inline void require(bool valid, const char* message = "Invalid ZIP data", Error::Kind kind = Error::Kind::Corrupt) {
    if (!valid) throw Error(kind, message);
}

inline void check_path(std::string_view path) {
    require(!path.empty() && path.size() <= 240 && path.find_first_of("\\:") == path.npos &&
            std::none_of(path.begin(), path.end(), [](unsigned char c) { return c < 32; }), "Unsafe entry path", Error::Kind::Path);
    while (!path.empty()) {
        const auto end = path.find('/');
        const auto part = path.substr(0, end);
        require(!part.empty() && part != "." && part != "..", "Unsafe entry path", Error::Kind::Path);
        if (end == path.npos) break;
        path.remove_prefix(end + 1);
    }
}

// RFC 1951. The input and output limits apply to all blocks together.
struct Bits {
    std::string_view data;
    std::size_t pos = 0;
    unsigned read(unsigned n) {
        require(pos + n <= data.size() * 8);
        unsigned value = 0;
        for (unsigned i = 0; i < n; ++i, ++pos)
            value |= ((static_cast<unsigned char>(data[pos / 8]) >> (pos % 8)) & 1u) << i;
        return value;
    }
};

struct Codes {
    std::array<unsigned, 16> count{}, start{}, offset{};
    std::vector<unsigned> symbols;

    explicit Codes(const std::vector<unsigned>& lengths) {
        for (auto n : lengths) if (n) ++count[n];
        for (unsigned n = 1; n <= 15; ++n) {
            start[n] = (start[n - 1] + count[n - 1]) * 2;
            require(start[n] + count[n] <= (1u << n));
            offset[n] = static_cast<unsigned>(symbols.size());
            for (unsigned i = 0; i < lengths.size(); ++i)
                if (lengths[i] == n) symbols.push_back(i);
        }
    }

    unsigned next(Bits& bits) const {
        unsigned code = 0;
        for (unsigned n = 1; n <= 15; ++n) {
            code = code * 2 + bits.read(1);
            if (code - start[n] < count[n]) return symbols[offset[n] + code - start[n]];
        }
        throw Error(Error::Kind::Corrupt, "Invalid ZIP code");
    }
};

inline std::string inflate(std::string_view data, unsigned size, unsigned& blocks) {
    Bits bits{data};
    std::string out;
    out.reserve(size);
    bool last = false;
    while (!last) {
        require(++blocks <= 4096, "ZIP block limit", Error::Kind::Limit);
        last = bits.read(1) != 0;
        const unsigned type = bits.read(2);
        require(type != 3);
        if (!type) {
            bits.pos = (bits.pos + 7) / 8 * 8;
            const auto len = bits.read(16);
            require((len ^ bits.read(16)) == 65535 && len <= size - out.size());
            for (unsigned i = 0; i < len; ++i) out.push_back(static_cast<char>(bits.read(8)));
            continue;
        }
        std::vector<unsigned> literal(288, 8), distance(32, 5);
        if (type == 1) {
            std::fill(literal.begin() + 144, literal.begin() + 256, 9);
            std::fill(literal.begin() + 256, literal.begin() + 280, 7);
        } else {
            const unsigned nl = bits.read(5) + 257;
            const unsigned nd = bits.read(5) + 1;
            const unsigned nc = bits.read(4) + 4;
            require(nl <= 286);
            constexpr unsigned order[] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
            std::vector<unsigned> header(19), lengths;
            for (unsigned i = 0; i < nc; ++i) header[order[i]] = bits.read(3);
            const Codes codes(header);
            while (lengths.size() < nl + nd) {
                const auto c = codes.next(bits);
                if (c <= 15) lengths.push_back(c);
                else {
                    require(c != 16 || !lengths.empty());
                    const unsigned repeat = c == 18 ? bits.read(7) + 11 : bits.read(c - 14) + 3;
                    const unsigned value = c == 16 ? lengths.back() : 0;
                    lengths.insert(lengths.end(), repeat, value);
                }
            }
            require(lengths.size() == nl + nd && lengths[256] != 0);
            literal.assign(lengths.begin(), lengths.begin() + nl);
            distance.assign(lengths.begin() + nl, lengths.end());
        }
        const Codes lit(literal), dist(distance);
        for (;;) {
            const auto symbol = lit.next(bits);
            if (symbol == 256) break;
            require(out.size() < size && symbol <= 285);
            if (symbol < 256) {
                out.push_back(static_cast<char>(symbol));
                continue;
            }
            constexpr unsigned lengths[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
            const unsigned index = symbol - 257;
            const auto len = lengths[index] + bits.read(index < 8 || index == 28 ? 0 : index / 4 - 1);
            const auto d = dist.next(bits);
            require(d < 30);
            const unsigned extra = d < 4 ? 0 : d / 2 - 1;
            const unsigned back = d < 4 ? d + 1 : ((2 + d % 2) << extra) + 1 + bits.read(extra);
            require(back <= out.size() && len <= size - out.size());
            for (unsigned i = 0; i < len; ++i) out.push_back(out[out.size() - back]);
        }
    }
    require(out.size() == size && (bits.pos + 7) / 8 == data.size());
    return out;
}

template<class Accept, class Charge>
void read(std::string_view zip, Accept accept, Charge charge) {
    require(zip.size() >= 22 && zip.size() <= max_archive, "Invalid ZIP size");
    auto word = [&](std::size_t at) -> unsigned {
        require(at + 2 <= zip.size());
        return static_cast<unsigned char>(zip[at]) + 256u * static_cast<unsigned char>(zip[at + 1]);
    };
    auto number = [&](std::size_t at) { return word(at) | (word(at + 2) << 16); };
    const auto end = zip.rfind("PK\005\006");
    require(end != zip.npos && end + 22 + word(end + 20) == zip.size() && number(end + 4) == 0);
    const auto count = word(end + 10);
    require(count <= max_files && count == word(end + 8), "ZIP file count or disk limit", Error::Kind::Limit);
    const std::size_t directory = number(end + 16);
    require(directory + number(end + 12) == end);
    std::size_t pos = directory, remaining = max_total, compressed = directory;
    unsigned blocks = 0;
    for (unsigned i = 0; i < count; ++i) {
        require(pos + 46 <= end && number(pos) == 0x02014b50 && !word(pos + 34));
        const auto flags = word(pos + 8), method = word(pos + 10);
        const auto packed = number(pos + 20), size = number(pos + 24);
        const std::size_t local = number(pos + 42);
        require(local + 30 <= directory && number(local) == 0x04034b50);
        require(!((flags | word(local + 6)) & 0x2041), "Encrypted ZIP entry", Error::Kind::Encrypted);
        require(flags == word(local + 6) && !(flags & ~0x80eu) && method == word(local + 8) &&
                (method == 0 || method == 8), "Unsupported ZIP entry", Error::Kind::Unsupported);
        require(size <= max_file && size <= remaining && packed <= compressed, "ZIP size limit", Error::Kind::Limit);
        compressed -= packed;
        remaining -= size;
        const auto name = zip.substr(pos + 46, word(pos + 28));
        check_path(name);
        const auto start = local + 30 + word(local + 26) + word(local + 28);
        require(start + packed <= directory && zip.substr(local + 30, word(local + 26)) == name);
        const auto crc = number(pos + 16);
        if (!(flags & 8))
            require(number(local + 14) == crc && number(local + 18) == packed && number(local + 22) == size);
        charge(name, size);
        const auto bytes = zip.substr(start, packed);
        require(method || size == packed);
        auto data = method ? inflate(bytes, size, blocks) : std::string(bytes);
        std::uint32_t check = 0xffffffffu;
        for (unsigned char c : data) {
            check ^= c;
            for (int j = 0; j < 8; ++j) check = (check >> 1) ^ ((check & 1) ? 0xedb88320u : 0u);
        }
        require(~check == crc, "ZIP checksum mismatch");
        if (!name.ends_with('/')) accept(std::string(name), std::move(data));
        else require(data.empty());
        pos += 46 + word(pos + 28) + word(pos + 30) + word(pos + 32);
    }
    require(pos == end);
}

template<class Accept>
void read(std::string_view zip, Accept accept) {
    read(zip, accept, [](std::string_view, unsigned) {});
}

}  // namespace kr::gerber_zip
