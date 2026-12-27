// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand

#include "kr/scene_2d.hpp"

#include <algorithm>
#include <bit>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr::scene2d {
namespace {

using Word = std::uint32_t;
constexpr Word magic = 0x44325248;  // HR2D
constexpr Word header = 14;
constexpr Word max_bytes = 64u << 20;

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

struct Layout {
    Word instances, objects, layers, primitives, coords, text, pixels;
    Word object_at, layer_at, primitive_at, coord_at, text_at, size;

    Layout(Word i, Word o, Word l, Word p, Word c, Word t, Word b)
        : instances(i), objects(o), layers(l), primitives(p), coords(c), text(t), pixels(b) {
        require(i <= 4096 && o <= 262144 && l && l <= 1024 && p <= 262144 &&
                c <= 8388608 && t <= (8u << 20) && b <= (32u << 20), "Invalid scene counts");
        // All offsets through coord_at count words. The caps above also bound the sum on 32-bit hosts.
        object_at = header + 2 * i;
        layer_at = object_at + 3 * o;
        primitive_at = layer_at + 7 * l;
        coord_at = primitive_at + 5 * p;
        text_at = 4 * (coord_at + c);
        size = text_at + t + b;
        require(size <= max_bytes, "Scene exceeds 64 MiB");
    }
};

bool valid_text(std::string_view s) {
    for (std::size_t i = 0; i < s.size();) {
        auto byte = [&] { return static_cast<unsigned char>(s[i++]); };
        const auto first = byte();
        if (first == 0) return false;
        if (first < 128) continue;
        if (first < 0xc2 || first > 0xf4) return false;
        const int n = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
        Word cp = first & (0x3f >> n);
        for (int j = 0; j < n; ++j) {
            if (i == s.size()) return false;
            const auto next = byte();
            if ((next & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (next & 63);
        }
        if ((n == 2 && cp < 0x800) || (n == 3 && cp < 0x10000) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) return false;
    }
    return true;
}

struct Packet {
    std::string_view bytes;

    Word word(Word index) const {
        const auto* p = reinterpret_cast<const unsigned char*>(bytes.data() + 4 * index);
        return Word(p[0]) | (Word(p[1]) << 8) | (Word(p[2]) << 16) | (Word(p[3]) << 24);
    }

    Layout layout() const {
        require(bytes.size() >= 4 * header && bytes.size() <= max_bytes, "Invalid scene length");
        require(word(0) == magic && word(1) == 1 && word(2) <= 1 && word(3) == 1 && word(6),
                "Invalid scene header");
        Layout a(word(7), word(8), word(9), word(10), word(11), word(12), word(13));
        require(a.size == bytes.size() && (word(2) == 1) == (a.instances != 0), "Invalid scene layout");
        return a;
    }

    // Walk every reference without allocating a table or following a parent chain.
    void check(const Layout& a) const {
        Word text = a.text_at, coord = 0, pixels = 0;
        auto string = [&](Word len) {
            require(len && len <= 65536 && len <= a.text_at + a.text - text &&
                    valid_text(bytes.substr(text, len)), "Invalid scene text");
            text += len;
        };
        for (Word i = 0; i < a.instances; ++i) {
            string(word(header + 2 * i));
            const Word parent = word(header + 2 * i + 1);
            require(i ? parent < i : parent == none, "Invalid sheet parent");
        }
        for (Word i = 0; i < a.objects; ++i) {
            const Word at = a.object_at + 3 * i;
            string(word(at));
            const Word instance = word(at + 1), parent = word(at + 2);
            require(a.instances ? instance < a.instances : instance == none, "Invalid sheet instance");
            require(parent == none || (parent < i && word(a.object_at + 3 * parent + 1) == instance),
                    "Invalid object parent");
        }
        // Layer names precede all labels in the text section.
        for (Word i = 0; i < a.layers; ++i) string(word(a.layer_at + 7 * i));
        Word index = 0;
        for (Word i = 0; i < a.layers; ++i) {
            const Word at = a.layer_at + 7 * i;
            require(word(at + 1) <= 255, "Invalid layer opacity");
            for (Word pass = 0; pass < 5; ++pass) {
                const Word end = word(at + 2 + pass);
                require(index <= end && end <= a.primitives, "Invalid layer range");
                for (; index < end; ++index) {
                    const Word row = a.primitive_at + 5 * index;
                    const Shape shape = Shape(word(row + 1));
                    const Word n = word(row + 3), len = word(row + 4);
                    require(word(row) < a.objects && word(row + 2) == coord && n <= a.coords - coord,
                            "Invalid primitive reference");
                    auto value = [&](Word k) { return std::bit_cast<std::int32_t>(word(a.coord_at + coord + k)); };
                    if (pass == 3) {
                        require(shape == Shape::label && n == 4 && value(2) > 0, "Invalid label");
                        string(len);
                    } else if (pass == 4) {
                        require(shape == Shape::image && n == 6 && value(2) > 0 && value(3) > 0 &&
                                value(4) > 0 && value(5) > 0 && len <= a.pixels - pixels &&
                                4ull * value(4) * value(5) == len, "Invalid image");
                        pixels += len;
                    } else {
                        require(!len && (pass == 1 || shape == Shape::polygon ||
                                (pass == 2 && shape == Shape::circle)), "Invalid layer shape");
                        const bool valid =
                            (shape == Shape::polygon && n >= 6 && n % 2 == 0) ||
                            (shape == Shape::circle && n == 3 && value(2) > 0) ||
                            (shape == Shape::round_rect && n == 6 && value(2) > 0 && value(3) > 0 &&
                             value(4) >= 0 && value(4) <= std::min(value(2), value(3)) / 2) ||
                            (shape == Shape::line && n == 5 && value(4) > 0) ||
                            (shape == Shape::arc && n == 7 && value(6) > 0);
                        require(valid, "Invalid scene geometry");
                    }
                    coord += n;
                }
            }
        }
        require(index == a.primitives && coord == a.coords && text == a.text_at + a.text &&
                pixels == a.pixels, "Unused scene data");
    }

    void unique_ids(const Layout& a) const {
        Word text = a.text_at;
        auto table = [&](Word at, Word stride, Word count) {
            std::set<std::pair<Word, std::string_view>> ids;
            for (Word i = 0; i < count; ++i, at += stride) {
                const auto id = bytes.substr(text, word(at));
                const Word scope = at >= a.object_at && at < a.layer_at ? word(at + 1) : none;
                require(ids.emplace(scope, id).second, "Duplicate scene identity");
                text += word(at);
            }
        };
        table(header, 2, a.instances);
        table(a.object_at, 3, a.objects);
        table(a.layer_at, 7, a.layers);
    }
};

Word bounded(std::size_t n) {
    require(n <= max_bytes, "Scene array exceeds 64 MiB");
    return static_cast<Word>(n);
}

}  // namespace

std::string encode(const Scene& scene) {
    Word text = 0, pixels = 0;
    auto add = [](Word& total, std::size_t n) { total = bounded(total + bounded(n)); };
    for (const auto& i : scene.instances) add(text, i.id.size());
    for (const auto& o : scene.objects) add(text, o.id.size());
    for (const auto& l : scene.layers) add(text, l.id.size());
    for (const auto& p : scene.primitives) {
        require((p.label.empty() || p.shape == Shape::label) && (p.rgba.empty() || p.shape == Shape::image),
                "Unexpected scene payload");
        add(text, p.label.size());
        add(pixels, p.rgba.size());
    }
    Layout a(bounded(scene.instances.size()), bounded(scene.objects.size()), bounded(scene.layers.size()),
             bounded(scene.primitives.size()), bounded(scene.coordinates.size()), text, pixels);
    std::string out;
    out.reserve(a.size);
    auto put = [&](Word x) {
        for (int j = 0; j < 4; ++j) out.push_back(static_cast<char>((x >> (j * 8)) & 255));
    };
    for (Word w : {magic, Word(1), Word(scene.view), Word(1), Word(scene.revision), Word(scene.revision >> 32),
                   scene.tolerance_nm, a.instances, a.objects, a.layers, a.primitives, a.coords, text, pixels}) put(w);
    for (const auto& i : scene.instances) {
        put(Word(i.id.size()));
        put(i.parent);
    }
    for (const auto& o : scene.objects) {
        put(Word(o.id.size()));
        put(o.instance);
        put(o.parent);
    }
    for (const auto& l : scene.layers) {
        put(Word(l.id.size()));
        put(l.opacity);
        for (Word end : l.ends) put(end);
    }
    for (const auto& p : scene.primitives) {
        put(p.object);
        put(Word(p.shape));
        put(p.first);
        put(p.count);
        put(Word(p.label.size() + p.rgba.size()));
    }
    for (auto v : scene.coordinates) put(Word(v));
    for (const auto& i : scene.instances) out += i.id;
    for (const auto& o : scene.objects) out += o.id;
    for (const auto& l : scene.layers) out += l.id;
    for (const auto& p : scene.primitives) out += p.label;
    for (const auto& p : scene.primitives) out += p.rgba;
    const Packet packet{out};
    packet.check(packet.layout());
    packet.unique_ids(a);
    return out;
}

Scene decode(std::string_view bytes) {
    const Packet packet{bytes};
    const auto a = packet.layout();
    packet.check(a);
    packet.unique_ids(a);
    auto word = [&](Word i) { return packet.word(i); };
    Word text = a.text_at, pixels = text + a.text;
    auto take = [&](Word& offset, Word n) {
        std::string s(bytes.substr(offset, n));
        offset += n;
        return s;
    };
    Scene scene;
    scene.view = View(word(2));
    scene.revision = word(4) | (std::uint64_t(word(5)) << 32);
    scene.tolerance_nm = word(6);
    scene.instances.reserve(a.instances);
    scene.objects.reserve(a.objects);
    scene.layers.reserve(a.layers);
    scene.primitives.reserve(a.primitives);
    scene.coordinates.reserve(a.coords);
    for (Word at = header; at < a.object_at; at += 2)
        scene.instances.push_back({take(text, word(at)), word(at + 1)});
    for (Word at = a.object_at; at < a.layer_at; at += 3)
        scene.objects.push_back({take(text, word(at)), word(at + 1), word(at + 2)});
    for (Word at = a.layer_at; at < a.primitive_at; at += 7) {
        Layer layer{take(text, word(at)), word(at + 1)};
        for (Word i = 0; i < 5; ++i) layer.ends[i] = word(at + 2 + i);
        scene.layers.push_back(std::move(layer));
    }
    for (Word at = a.primitive_at; at < a.coord_at; at += 5) {
        Primitive p{word(at), Shape(word(at + 1)), word(at + 2), word(at + 3)};
        if (p.shape == Shape::label) p.label = take(text, word(at + 4));
        if (p.shape == Shape::image) p.rgba = take(pixels, word(at + 4));
        scene.primitives.push_back(std::move(p));
    }
    for (Word i = 0; i < a.coords; ++i)
        scene.coordinates.push_back(std::bit_cast<std::int32_t>(word(a.coord_at + i)));
    return scene;
}

}  // namespace kr::scene2d
