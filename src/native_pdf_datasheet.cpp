// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/native_pdf_datasheet.hpp"

#include "gerber_zip.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <charconv>
#include "kr/portable_from_chars.hpp"
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <utility>

namespace kr::pdf_datasheet {
namespace {

using View = std::string_view;
using gerber_zip::Bits;
using gerber_zip::Codes;

void check(bool condition, Status status = Status::InvalidPdf) {
    if (!condition) throw status;
}

void budget(bool fits) {
    check(fits, Status::LimitExceeded);
}

// ZIP knows the exact output size in advance. PDF only supplies the compressed
// length, so reuse the bit reader and canonical codes with a running budget.
std::pair<Codes, Codes> tables(Bits& bits, unsigned type) {
    if (type == 1) {
        std::vector<unsigned> lengths(288, 8);
        std::fill(lengths.begin() + 144, lengths.begin() + 256, 9);
        std::fill(lengths.begin() + 256, lengths.begin() + 280, 7);
        return {Codes(lengths), Codes(std::vector<unsigned>(32, 5))};
    }
    const unsigned literals = 257 + bits.read(5);
    const unsigned distances = 1 + bits.read(5);
    const unsigned count = 4 + bits.read(4);
    check(type == 2 && literals <= 286 && distances <= 30);
    constexpr unsigned order[] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    std::vector<unsigned> header(19), lengths;
    for (unsigned i = 0; i < count; ++i) header[order[i]] = bits.read(3);
    const Codes codes(header);
    while (lengths.size() < literals + distances) {
        const unsigned symbol = codes.next(bits);
        if (symbol < 16) {
            lengths.push_back(symbol);
        } else {
            check(symbol != 16 || !lengths.empty());
            const unsigned n = symbol == 18 ? 11 + bits.read(7) : 3 + bits.read(symbol - 14);
            const unsigned value = symbol == 16 ? lengths.back() : 0;
            lengths.insert(lengths.end(), n, value);
        }
    }
    check(lengths.size() == literals + distances && lengths[256]);
    const auto split = lengths.begin() + literals;
    return {Codes({lengths.begin(), split}), Codes({split, lengths.end()})};
}

std::string flate(View stream, std::size_t cap, unsigned& blocks) {
    check(stream.size() >= 6);
    const auto byte = [&](std::size_t i) { return static_cast<unsigned char>(stream[i]); };
    check((byte(0) & 15) == 8 && byte(0) <= 0x78 && !(byte(1) & 32) &&
          (256 * byte(0) + byte(1)) % 31 == 0);
    const unsigned window = 256u << (byte(0) >> 4);
    Bits bits{stream.substr(2, stream.size() - 6)};
    std::string out;
    bool last = false;
    while (!last) {
        budget(++blocks <= 65536);
        last = bits.read(1) != 0;
        const auto type = bits.read(2);
        if (type == 0) {
            bits.pos = (bits.pos + 7) & ~std::size_t{7};
            const auto len = bits.read(16);
            check((len ^ bits.read(16)) == 65535);
            budget(len <= cap - out.size());
            for (unsigned i = 0; i < len; ++i) out.push_back(static_cast<char>(bits.read(8)));
            continue;
        }
        const auto [literal, distance] = tables(bits, type);
        for (;;) {
            const auto symbol = literal.next(bits);
            if (symbol == 256) break;
            if (symbol < 256) {
                budget(out.size() < cap);
                out.push_back(static_cast<char>(symbol));
                continue;
            }
            check(symbol <= 285);
            constexpr unsigned bases[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,
                                          59,67,83,99,115,131,163,195,227,258};
            const auto i = symbol - 257;
            const auto len = bases[i] + bits.read(i < 8 || i == 28 ? 0 : i / 4 - 1);
            const auto d = distance.next(bits);
            check(d < 30);
            const unsigned extra = d < 4 ? 0 : d / 2 - 1;
            const auto back = d < 4 ? d + 1 : ((2 + d % 2) << extra) + 1 + bits.read(extra);
            check(back <= out.size() && back <= window);
            budget(len <= cap - out.size());
            for (unsigned j = 0; j < len; ++j) out.push_back(out[out.size() - back]);
        }
    }
    check((bits.pos + 7) / 8 == bits.data.size());
    unsigned a = 1, b = 0;
    for (unsigned char c : out) {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    unsigned checksum = 0;
    for (auto i = stream.size() - 4; i < stream.size(); ++i) checksum = checksum * 256 + byte(i);
    check(checksum == (b << 16 | a));
    return out;
}

bool space(char c) {
    return c == 0 || c == ' ' || c == '\r' || c == '\n' || c == '\t' || c == '\f';
}
bool digit(char c) { return c >= '0' && c <= '9'; }
bool letter(char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
bool delimiter(char c) { return space(c) || View("()<>[]{}/%").find(c) != View::npos; }

std::string upper(View text) {
    std::string s(text);
    for (auto& c : s) if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    return s;
}

template<class T>
std::optional<T> number(View token) {
    if (token.starts_with('+')) {
        token.remove_prefix(1);
        if (token.starts_with('-')) return {};
    }
    if (token.empty()) return {};
    T n{};
    const auto end = token.data() + token.size();
    const auto r = kr::from_chars_portable(token.data(), end, n);
    if (r.ec != std::errc{} || r.ptr != end || !std::isfinite(n)) return {};
    return n;
}

using Id = std::pair<unsigned, unsigned>;
enum class Kind { Word, Name, String, Array, Dict, Ref };

struct Value {
    Kind kind = Kind::Word;
    std::string text;
    std::vector<Value> items;
    std::map<std::string, Value, std::less<>> fields;
    Id id{};

    const Value* find(View key) const {
        auto it = fields.find(key);
        return it == fields.end() ? nullptr : &it->second;
    }
    const Value& get(View key) const {
        const auto* v = find(key);
        check(v != nullptr);
        return *v;
    }
    bool name(View s) const { return kind == Kind::Name && text == s; }
    unsigned integer() const {
        const auto n = number<unsigned>(text);
        check(kind == Kind::Word && n.has_value());
        return *n;
    }
    double real() const {
        const auto n = number<double>(text);
        check(kind == Kind::Word && n && std::abs(*n) <= 1e9);
        return *n;
    }
};

unsigned hex(char c) {
    if (digit(c)) return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    check(c >= 'A' && c <= 'F');
    return c - 'A' + 10;
}

struct Reader {
    View s;
    std::size_t& tokens;
    std::size_t max_tokens = 500000;

    char take() {
        check(!s.empty());
        const char c = s.front();
        s.remove_prefix(1);
        return c;
    }
    void skip() {
        while (!s.empty()) {
            if (s.front() == '%') {
                while (!s.empty() && s.front() != '\n' && s.front() != '\r') s.remove_prefix(1);
            } else if (space(s.front())) s.remove_prefix(1);
            else break;
        }
    }
    bool eat(View part) {
        if (!s.starts_with(part)) return false;
        s.remove_prefix(part.size());
        return true;
    }
    View word() {
        skip();
        std::size_t n = 0;
        while (n < s.size() && !delimiter(s[n])) ++n;
        check(n != 0);
        const auto w = s.substr(0, n);
        s.remove_prefix(n);
        return w;
    }
    unsigned integer() {
        const auto n = number<unsigned>(word());
        check(n.has_value());
        return *n;
    }

    std::string literal() {
        std::string result;
        unsigned depth = 1;
        while (depth) {
            char c = take();
            if (c == '(') ++depth;
            if (c == ')' && --depth == 0) break;
            if (c == '\\') {
                c = take();
                if (c == '\r' || c == '\n') {
                    if (c == '\r') eat("\n");
                    continue;
                }
                if (c >= '0' && c <= '7') {
                    unsigned n = c - '0';
                    for (int i = 0; i < 2 && !s.empty() && s.front() >= '0' && s.front() <= '7'; ++i)
                        n = n * 8 + (take() - '0');
                    c = static_cast<char>(n & 255);
                } else if (auto i = View("nrtbf").find(c); i != View::npos) c = "\n\r\t\b\f"[i];
            }
            result += c;
        }
        return result;
    }

    Value value(bool refs = true, unsigned depth = 0) {
        budget(depth <= 48 && ++tokens <= max_tokens);
        skip();
        Value v;
        if (eat("<<")) {
            v.kind = Kind::Dict;
            for (;;) {
                skip();
                if (eat(">>")) break;
                auto key = value(false, depth + 1);
                check(key.kind == Kind::Name);
                check(v.fields.emplace(std::move(key.text), value(refs, depth + 1)).second);
            }
        } else if (eat("[")) {
            v.kind = Kind::Array;
            for (;;) {
                skip();
                if (eat("]")) break;
                budget(v.items.size() < 65536);
                v.items.push_back(value(refs, depth + 1));
            }
        } else if (eat("(")) {
            v.kind = Kind::String;
            v.text = literal();
        } else if (eat("<")) {
            v.kind = Kind::String;
            bool high = true;
            while (!eat(">")) {
                const char c = take();
                if (space(c)) continue;
                if (high) v.text += static_cast<char>(hex(c) << 4);
                else v.text.back() |= static_cast<char>(hex(c));
                high = !high;
            }
        } else if (eat("/")) {
            v.kind = Kind::Name;
            while (!s.empty() && !delimiter(s.front())) {
                char c = take();
                if (c == '#') {
                    const auto hi = hex(take());
                    c = static_cast<char>(hi * 16 + hex(take()));
                }
                v.text += c;
            }
        } else {
            v.text = word();
            if (refs) {
                if (auto first = number<unsigned>(v.text)) {
                    Reader look = *this;
                    look.skip();
                    if (!look.s.empty() && digit(look.s.front())) {
                        auto second = number<unsigned>(look.word());
                        look.skip();
                        if (second && look.eat("R") && (look.s.empty() || delimiter(look.s.front()))) {
                            v.kind = Kind::Ref;
                            v.id = {*first, *second};
                            s = look.s;
                        }
                    }
                }
            }
        }
        return v;
    }
};

// Limit every indirect object to its physical extent. Stream bytes are never
// searched for object delimiters or interpreted as part of an adjacent object.
struct Object {
    Value value;
    std::optional<View> stream;
};

// PNG prediction for byte-oriented streams. Compact rows in place, retaining
// the reconstructed previous row for the Up, Average and Paeth filters.
void unfilter(std::string& data, unsigned columns) {
    const std::size_t stride = std::size_t(columns) + 1;
    check(columns && stride > columns && data.size() % stride == 0);
    std::size_t out = 0;
    for (std::size_t pos = 0; pos < data.size();) {
        const auto filter = static_cast<unsigned char>(data[pos++]);
        check(filter <= 4);
        for (unsigned i = 0; i < columns; ++i) {
            const int a = i ? static_cast<unsigned char>(data[out - 1]) : 0;
            const int b = out >= columns ? static_cast<unsigned char>(data[out - columns]) : 0;
            int delta = 0;
            if (filter == 1) delta = a;
            if (filter == 2) delta = b;
            if (filter == 3) delta = (a + b) / 2;
            if (filter == 4) {
                const int c = i && out >= columns ? static_cast<unsigned char>(data[out - columns - 1]) : 0;
                const auto x = std::abs(b - c), y = std::abs(a - c), z = std::abs(a + b - 2*c);
                delta = x <= y && x <= z ? a : y <= z ? b : c;
            }
            data[out++] = static_cast<char>(static_cast<unsigned char>(data[pos++]) + delta);
        }
    }
    data.resize(out);
}

struct CMap {
    std::map<std::string, std::string, std::less<>> glyphs;
    std::size_t min_width = 4, max_width = 1;
};

// Horizontal font metrics in thousandths of an em. A missing width makes the
// rest of the line unpositionable. Never substitute a character-count estimate.
struct Metrics {
    double ascent = 0, descent = 0, fallback = 0;
    bool identity = false;
    std::map<unsigned, double> widths;

    double width(unsigned code) const {
        const auto it = widths.find(code);
        return it == widths.end() ? fallback : it->second;
    }
};

struct Document {
    Limits limits;
    Extraction& result;
    const OcrPageCallback& ocr;
    View source;
    std::map<Id, Object> objects;
    std::map<Id, CMap> cmaps;
    std::map<const Value*, std::optional<Metrics>> metrics_cache;
    std::size_t width_count = 0;
    const Metrics* metrics(const Value* resources, View name);
    std::set<Id> visited;
    std::size_t tokens = 0, decoded = 0, streams = 0, mappings = 0, text_bytes = 0;
    unsigned blocks = 0;

    Document(Limits l, Extraction& out, const OcrPageCallback& callback)
        : limits(l), result(out), ocr(callback) {}

    const Object& object(const Value& ref) const {
        auto it = objects.find(ref.id);
        check(ref.kind == Kind::Ref && it != objects.end());
        return it->second;
    }
    const Value& deref(const Value& v) const {
        return v.kind == Kind::Ref ? object(v).value : v;
    }

    std::string decode_stream(const Object& obj) {
        budget(++streams <= 65536);
        check(obj.stream.has_value());
        const View data = *obj.stream;
        const auto cap = std::min(limits.max_stream_bytes, limits.max_total_bytes - decoded);
        const auto* filter = obj.value.find("Filter");
        if (!filter) {
            budget(data.size() <= cap);
            decoded += data.size();
            return std::string(data);
        }
        const auto& f = deref(*filter);
        check(f.name("FlateDecode") || (f.kind == Kind::Array && f.items.size() == 1 &&
              f.items.front().name("FlateDecode")), Status::Unsupported);
        // Permit small, highly repetitive streams but bound expansion before allocation.
        const auto ratio_cap = std::max<std::size_t>(65536, data.size() * 256);
        auto plain = flate(data, std::min(cap, ratio_cap), blocks);
        decoded += plain.size();
        if (const auto* p = obj.value.find("DecodeParms")) {
            const auto& params = deref(*p);
            const auto& v = params.kind == Kind::Array && params.items.size() == 1 ?
                            deref(params.items.front()) : params;
            check(v.kind == Kind::Dict || v.text == "null", Status::Unsupported);
            const auto predictor = v.find("Predictor") ? v.get("Predictor").integer() : 1;
            if (predictor != 1) {
                check(predictor >= 10 && predictor <= 15 &&
                      (!v.find("Colors") || v.get("Colors").integer() == 1) &&
                      (!v.find("BitsPerComponent") || v.get("BitsPerComponent").integer() == 8),
                      Status::Unsupported);
                unfilter(plain, v.find("Columns") ? v.get("Columns").integer() : 1);
            }
        }
        return plain;
    }

    void extent(Object& obj, bool exact = true) {
        const auto length = deref(obj.value.get("Length")).integer();
        check(length <= obj.stream->size());
        Reader end{obj.stream->substr(length), tokens};
        check(end.word() == "endstream" && end.word() == "endobj");
        if (exact) {
            end.skip();
            check(end.s.empty() || (end.s.starts_with("startxref") && obj.value.get("Type").name("XRef")));
        }
        obj.stream = obj.stream->substr(0, length);
    }

    // The newest entry wins, including frees. Keep physical boundaries even
    // for superseded objects so old streams cannot overlap current objects.
    struct Entry { unsigned type, field, extra; };
    std::map<unsigned, Entry> entries;
    std::set<std::size_t> boundaries;
    std::size_t records = 0;

    Value section(Reader& r, unsigned offset, bool latest) {
        std::set<unsigned> ids;
        auto add = [&](unsigned id, Entry e) {
            check(ids.insert(id).second && e.type <= 2);
            check(e.type == 2 || e.extra <= 65535);
            check(!e.type || (id && e.field));
            if (e.type == 1) {
                check(e.field < source.size());
                boundaries.insert(e.field);
            }
            entries.emplace(id, e);
        };
        Value trailer;
        if (r.eat("xref")) {
            for (;;) {
                r.skip();
                if (r.eat("trailer")) break;
                const auto first = r.integer(), count = r.integer();
                budget(count && count <= 200000 - records);
                records += count;
                check(first <= std::numeric_limits<unsigned>::max() - count);
                for (unsigned i = 0; i < count; ++i) {
                    const auto at = r.integer(), generation = r.integer();
                    const auto flag = r.word();
                    check(flag == "f" || (flag == "n" && at < offset));
                    add(first + i, {flag == "n" ? 1u : 0u, at, generation});
                }
            }
            trailer = r.value();
        } else {
            check(!r.s.empty() && digit(r.s.front()), latest ? Status::InvalidPdf : Status::Unsupported);
            const auto stream_id = r.integer();
            check(stream_id && r.integer() <= 65535);
            check(r.word() == "obj");
            Object obj{r.value(), {}};
            auto& dict = obj.value;
            check(dict.get("Type").name("XRef"));
            check(!dict.find("Encrypt"), Status::EncryptedUnsupported);
            check(r.word() == "stream" && (r.eat("\r\n") || r.eat("\n")));
            obj.stream = r.s;
            extent(obj, false);
            r.s.remove_prefix(obj.stream->size());
            check(r.word() == "endstream" && r.word() == "endobj");
            auto data = decode_stream(obj);
            const auto& widths = dict.get("W").items;
            check(widths.size() == 3);
            std::array<unsigned, 3> w{};
            for (unsigned i = 0; i < 3; ++i) {
                w[i] = widths[i].integer();
                check(w[i] <= 8);
            }
            View bytes = data;
            auto field = [&](unsigned width) {
                check(width <= bytes.size());
                unsigned n = 0;
                for (unsigned char c : bytes.substr(0, width)) {
                    check(n <= std::numeric_limits<unsigned>::max() / 256);
                    n = n * 256 + c;
                }
                bytes.remove_prefix(width);
                return n;
            };
            const auto size = dict.get("Size").integer();
            check(stream_id < size);
            auto range = [&](unsigned first, unsigned count) {
                check(first < size && count && count <= size - first);
                budget(count <= 200000 - records);
                records += count;
                for (unsigned i = 0; i < count; ++i)
                    add(first + i, {w[0] ? field(w[0]) : 1u, field(w[1]), field(w[2])});
            };
            if (auto* index = dict.find("Index")) {
                check(index->items.size() % 2 == 0);
                for (std::size_t i = 0; i < index->items.size(); i += 2)
                    range(index->items[i].integer(), index->items[i+1].integer());
            } else range(0, size);
            check(bytes.empty());
            trailer = std::move(dict);
        }
        r.skip();
        check(!latest || r.s.empty());
        check(!trailer.find("Encrypt"), Status::EncryptedUnsupported);
        check(!trailer.find("XRefStm"), Status::Unsupported);
        check(!ids.empty() && *ids.rbegin() < trailer.get("Size").integer());
        return trailer;
    }

    void unpack(unsigned container, const std::map<unsigned, unsigned>& wanted) {
        auto it = objects.find({container, 0});
        check(it != objects.end() && it->second.stream);
        auto& obj = it->second;
        const auto& dict = obj.value;
        check(dict.get("Type").name("ObjStm"));
        const auto n = dict.get("N").integer(), first = dict.get("First").integer();
        budget(n && n <= 65536);
        check(wanted.rbegin()->first < n);
        const auto data = decode_stream(obj);
        check(first < data.size());
        Reader header{View(data).substr(0, first), tokens};
        const auto body = View(data).substr(first);
        std::vector<Id> members;
        std::set<unsigned> seen;
        for (unsigned i = 0; i < n; ++i) {
            const auto id = header.integer(), at = header.integer();
            check(id && id != container && seen.insert(id).second && at < body.size());
            check(i ? at > members.back().second : at == 0);
            members.emplace_back(id, at);
        }
        header.skip();
        check(header.s.empty());
        for (const auto& [index, id] : wanted) {
            const auto [actual, at] = members[index];
            check(id == actual);
            const auto end = index + 1 < n ? members[index+1].second : body.size();
            Reader member{body.substr(at, end - at), tokens};
            auto value = member.value();
            member.skip();
            check(member.s.empty());
            objects.emplace(Id{id, 0}, Object{std::move(value), {}});
        }
    }

    void read(View bytes) {
        source = bytes;
        check(bytes.size() >= 9 && bytes.starts_with("%PDF-1.") && space(bytes[8]));
        check(bytes[7] >= '4' && bytes[7] <= '7', Status::Unsupported);
        while (!bytes.empty() && space(bytes.back())) bytes.remove_suffix(1);
        check(bytes.ends_with("%%EOF"));
        bytes.remove_suffix(5);
        const auto start = bytes.rfind("startxref");
        check(start != View::npos);
        Reader footer{bytes.substr(start + 9), tokens};
        auto offset = footer.integer();
        footer.skip();
        check(footer.s.empty() && offset < start);
        boundaries.insert(start);
        Value catalog;
        std::set<unsigned> chain;
        for (;;) {
            budget(chain.size() < 64);
            check(offset < start && chain.insert(offset).second);
            boundaries.insert(offset);
            Reader r{bytes.substr(offset, start - offset), tokens};
            const auto trailer = section(r, offset, chain.size() == 1);
            if (catalog.kind != Kind::Ref && trailer.find("Root")) catalog = trailer.get("Root");
            if (!trailer.find("Prev")) break;
            offset = trailer.get("Prev").integer();
        }
        std::map<unsigned, std::map<unsigned, unsigned>> compressed;
        for (const auto& [id, e] : entries) {
            if (e.type == 0) continue;
            if (e.type == 2) {
                check(compressed[e.field].emplace(e.extra, id).second);
                continue;
            }
            check(e.field < start);
            const auto end = *boundaries.upper_bound(e.field);
            Reader r{bytes.substr(e.field, end - e.field), tokens};
            check(r.integer() == id && r.integer() == e.extra && r.word() == "obj");
            Object obj{r.value(), {}};
            r.skip();
            if (r.eat("stream")) {
                check(obj.value.kind == Kind::Dict && (r.eat("\r\n") || r.eat("\n")));
                obj.stream = r.s;
            } else {
                check(r.word() == "endobj");
                r.skip();
                check(r.s.empty());
            }
            objects.emplace(Id{id, e.extra}, std::move(obj));
        }
        // Object streams may not depend on other object streams for their
        // length. Decode each once and cache only live members.
        for (auto& [id, obj] : objects)
            if (obj.stream && compressed.contains(id.first)) extent(obj);
        for (const auto& [container, wanted] : compressed) unpack(container, wanted);
        for (auto& [id, obj] : objects)
            if (obj.stream && !compressed.contains(id.first)) extent(obj);
        const auto& root = object(catalog).value;
        check(root.get("Type").name("Catalog"));
        pages(root.get("Pages"), nullptr, nullptr, 0);
        check(!result.media_boxes.empty());
    }

    void pages(const Value& ref, const Value* box, const Value* resources, unsigned depth) {
        budget(depth <= 64);
        check(visited.insert(ref.id).second);
        const auto& node = object(ref).value;
        if (const auto* own = node.find("MediaBox")) box = &deref(*own);
        if (const auto* own = node.find("Resources")) resources = &deref(*own);
        if (node.get("Type").name("Pages")) {
            const auto& kids = deref(node.get("Kids"));
            const auto before = result.media_boxes.size();
            check(kids.kind == Kind::Array);
            for (auto& child : kids.items) pages(child, box, resources, depth + 1);
            check(result.media_boxes.size() - before == deref(node.get("Count")).integer());
            return;
        }
        check(depth && node.get("Type").name("Page") && box && box->items.size() == 4);
        budget(result.media_boxes.size() < limits.max_pages);
        auto& points = result.media_boxes.emplace_back();
        for (unsigned i = 0; i < 4; ++i) points[i] = deref(box->items[i]).real();
        check(points[2] > points[0] && points[3] > points[1]);
        auto& page = result.pages.emplace_back();
        const auto before = result.spans.size();
        if (const auto* c = node.find("Contents")) {
            std::string content;
            auto append = [&](const Value& stream) {
                content += decode_stream(object(stream));
                content += '\n';
            };
            const auto& v = deref(*c);
            if (v.kind == Kind::Array) {
                for (auto& stream : v.items) append(stream);
            } else append(*c);
            text(content, resources);
        }
        if (before != result.spans.size() || !resources || !resources->find("XObject")) return;
        for (const auto& [name, x] : deref(resources->get("XObject")).fields) {
            budget(++tokens <= 4000000);
            const auto* subtype = deref(x).find("Subtype");
            if (!subtype || !subtype->name("Image")) continue;
            page.needs_ocr = true;
            if (ocr) recognize(page);
            break;
        }
    }

    void recognize(PageExtraction& page);
    const CMap* font(const Value* resources, View name);
    void text(View content, const Value* resources);
};

bool valid_utf8(View s) {
    while (!s.empty()) {
        const auto c = static_cast<unsigned char>(s.front());
        s.remove_prefix(1);
        if (c < 128) continue;
        if (c < 0xc2 || c > 0xf4) return false;
        const unsigned n = c < 0xe0 ? 1 : c < 0xf0 ? 2 : 3;
        if (s.size() < n) return false;
        unsigned cp = c & (63u >> n);
        for (unsigned char part : s.substr(0, n)) {
            if ((part & 192) != 128) return false;
            cp = cp * 64 + (part & 63);
        }
        if ((n == 2 && cp < 2048) || (n == 3 && cp < 65536) ||
            (cp >= 0xd800 && cp <= 0xdfff) || cp > 0x10ffff) return false;
        s.remove_prefix(n);
    }
    return true;
}

void Document::recognize(PageExtraction& page) {
    std::vector<TextSpan> spans;
    try {
        spans = ocr(source, result.pages.size());
    } catch (...) {
        return; // A failed local adapter leaves the page explicitly unresolved.
    }
    budget(spans.size() <= 250000 - result.spans.size());
    for (const auto& span : spans) {
        budget(span.text.size() <= 65536 && span.text.size() <= limits.max_total_bytes - decoded);
        decoded += span.text.size();
        if (!std::isfinite(span.x_pt) || !std::isfinite(span.y_pt) || !valid_utf8(span.text)) return;
    }
    for (auto& span : spans) {
        if (std::all_of(span.text.begin(), span.text.end(), space)) continue;
        span.page = result.pages.size();
        result.spans.push_back(std::move(span));
        page.extraction_source = "ocr_callback";
        page.needs_ocr = false;
    }
}

struct Matrix {
    double a = 1, b = 0, c = 0, d = 1, x = 0, y = 0;
    Matrix compose(Matrix m) const {
        Matrix r{a*m.a + c*m.b, b*m.a + d*m.b, a*m.c + c*m.d, b*m.c + d*m.d,
                 a*m.x + c*m.y + x, b*m.x + d*m.y + y};
        for (double v : {r.a, r.b, r.c, r.d, r.x, r.y}) check(std::abs(v) <= 1e12);
        return r;
    }
};

// Convert the common single-byte text repertoire and BOM-marked UTF-16BE.
// Never copy arbitrary binary string bytes into JSON.
std::string decode(View bytes, bool wide = false) {
    std::string out;
    if (bytes.starts_with("\xfe\xff")) {
        wide = true;
        bytes.remove_prefix(2);
    }
    auto unit = [&]() -> unsigned {
        check(bytes.size() >= 2);
        const unsigned value = static_cast<unsigned char>(bytes[0]) * 256u + static_cast<unsigned char>(bytes[1]);
        bytes.remove_prefix(2);
        return value;
    };
    while (!bytes.empty()) {
        unsigned c;
        if (wide) {
            c = unit();
            if (c >= 0xd800 && c <= 0xdbff) {
                const auto low = unit();
                check(low >= 0xdc00 && low <= 0xdfff);
                c = 0x10000 + (c - 0xd800) * 1024 + low - 0xdc00;
            } else check(c < 0xdc00 || c > 0xdfff);
        } else {
            c = static_cast<unsigned char>(bytes.front());
            bytes.remove_prefix(1);
        }
        if (c == 0x2212 || c == 0x2013 || c == 0x96) c = '-';
        if (c < 32 || c == 0xa0) c = ' ';
        if (c < 128) out += static_cast<char>(c);
        else {
            if (c >= 2048) {
                if (c >= 65536) {
                    out += static_cast<char>(0xf0 | (c >> 18));
                    out += static_cast<char>(0x80 | ((c >> 12) & 63));
                } else out += static_cast<char>(0xe0 | (c >> 12));
                out += static_cast<char>(0x80 | ((c >> 6) & 63));
            } else out += static_cast<char>(0xc0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 63));
        }
    }
    return out;
}

void increment(std::string& bytes) {
    for (auto it = bytes.rbegin(); it != bytes.rend(); ++it) {
        *it = static_cast<char>(static_cast<unsigned char>(*it) + 1);
        if (*it) return;
    }
    throw Status::InvalidPdf;
}

const CMap* Document::font(const Value* resources, View name) {
    if (!resources || !resources->find("Font")) return nullptr;
    const auto* font_ref = deref(resources->get("Font")).find(name);
    if (!font_ref) return nullptr;
    const auto* ref = deref(*font_ref).find("ToUnicode");
    if (!ref) return nullptr;
    const auto& stream = object(*ref);
    auto [it, fresh] = cmaps.try_emplace(ref->id);
    auto& map = it->second;
    if (!fresh) return &map;
    const auto data = decode_stream(stream);
    Reader r{data, tokens, 4000000};
    std::optional<unsigned> count;
    for (;;) {
        r.skip();
        if (r.s.empty()) break;
        const auto token = r.value(false);
        const bool range = token.kind == Kind::Word && token.text == "beginbfrange";
        if (!range && !(token.kind == Kind::Word && token.text == "beginbfchar")) {
            count = token.kind == Kind::Word ? number<unsigned>(token.text) : std::nullopt;
            continue;
        }
        check(count.has_value());
        budget(*count <= 65536);
        for (unsigned i = 0; i < *count; ++i) {
            auto lo = r.value(false);
            check(lo.kind == Kind::String && !lo.text.empty() && lo.text.size() <= 4);
            const auto hi = range ? r.value(false) : lo;
            check(hi.kind == Kind::String && hi.text.size() == lo.text.size() && hi.text >= lo.text);
            auto code = [](View bytes) {
                unsigned n = 0;
                for (unsigned char c : bytes) n = n * 256 + c;
                return n;
            };
            const auto distance = code(hi.text) - code(lo.text);
            budget(distance < 262144 - mappings);
            mappings += distance + 1;
            auto dest = r.value(false);
            const bool array = range && dest.kind == Kind::Array;
            check(!array || dest.items.size() == distance + 1);
            std::size_t index = 0;
            for (;;) {
                const auto& value = array ? dest.items[index++] : dest;
                check(value.kind == Kind::String && !value.text.empty() && value.text.size() <= 256);
                map.min_width = std::min(map.min_width, lo.text.size());
                map.max_width = std::max(map.max_width, lo.text.size());
                check(map.glyphs.emplace(lo.text, decode(value.text, true)).second);
                if (lo.text == hi.text) break;
                increment(lo.text);
                if (!array) increment(dest.text);
            }
        }
        check(r.word() == (range ? "endbfrange" : "endbfchar"));
        count.reset();
    }
    return &map;
}

const Metrics* Document::metrics(const Value* resources, View name) {
    if (!resources || !resources->find("Font")) return nullptr;
    const auto* ref = deref(resources->get("Font")).find(name);
    if (!ref) return nullptr;
    const auto& font = deref(*ref);
    auto [it, fresh] = metrics_cache.try_emplace(&font);
    if (!fresh) return it->second ? &*it->second : nullptr;
    Metrics m;
    try {
        // Standard PDF fonts can omit their descriptor and widths. Use
        // the published ASCII advance cells for the regular faces.
        if (!font.find("Widths") && !font.find("DescendantFonts")) {
            const auto& face = font.get("BaseFont");
            if (face.name("Helvetica")) {
                static constexpr unsigned widths[] = {
                    278,278,355,556,556,889,667,191,333,333,389,584,278,333,278,278,
                    556,556,556,556,556,556,556,556,556,556,278,278,584,584,584,556,
                    1015,667,667,722,722,667,611,778,722,278,500,667,556,833,722,778,
                    667,778,722,667,611,722,667,944,667,667,611,278,278,278,469,556,
                    333,556,556,500,556,556,278,556,556,222,222,500,222,833,556,556,
                    556,556,333,500,278,556,500,722,500,500,500,334,260,334,584};
                width_count += std::size(widths) + 2;
                budget(width_count <= 1000000);
                for (unsigned i = 0; i < std::size(widths); ++i) m.widths[i + 32] = widths[i];
                if (const auto* encoding = font.find("Encoding")) {
                    if (!deref(*encoding).name("WinAnsiEncoding")) return nullptr;
                } else {
                    m.widths[39] = 222; // StandardEncoding quoteright
                    m.widths[96] = 222; // quoteleft
                }
                m.widths[176] = 400; // degree
                m.widths[177] = 584;
                m.ascent = 718;
                m.descent = -207;
            } else if (face.name("Courier")) {
                m.fallback = 600;
                m.ascent = 629;
                m.descent = -157;
            } else return nullptr;
        } else {
            const Value* base = &font;
            if (font.find("DescendantFonts")) {
                if (!font.get("Encoding").name("Identity-H")) return nullptr;
                const auto& fonts = deref(font.get("DescendantFonts")).items;
                check(fonts.size() == 1);
                base = &deref(fonts.front());
                m.identity = true;
                m.fallback = base->find("DW") ? deref(base->get("DW")).real() : 1000;
            }
            const auto& descriptor = deref(base->get("FontDescriptor"));
            m.ascent = deref(descriptor.get("Ascent")).real();
            m.descent = deref(descriptor.get("Descent")).real();
            auto add = [&](unsigned code, double width) {
                budget(++width_count <= 1000000);
                check(code <= 65535);
                m.widths[code] = width;
            };
            if (!m.identity) {
                unsigned code = deref(font.get("FirstChar")).integer();
                for (const auto& value : deref(font.get("Widths")).items)
                    add(code++, deref(value).real());
            } else if (base->find("W")) {
                const auto& widths = deref(base->get("W")).items;
                for (std::size_t i = 0; i < widths.size();) {
                    auto code = widths[i++].integer();
                    check(i < widths.size());
                    const auto& next = deref(widths[i++]);
                    if (next.kind == Kind::Array) {
                        for (const auto& w : next.items) add(code++, deref(w).real());
                    } else {
                        const auto end = next.integer();
                        check(i < widths.size() && end >= code && end <= 65535);
                        const auto width = deref(widths[i++]).real();
                        for (; code <= end; ++code) add(code, width);
                    }
                }
            }
        }
        check(m.ascent > m.descent);
    } catch (Status status) {
        if (status == Status::LimitExceeded) throw;
        return nullptr; // Keep baseline extraction available for malformed fonts.
    }
    return &it->second.emplace(std::move(m));
}

void Document::text(View content, const Value* resources) {
    struct State {
        Matrix ctm;
        const CMap* cmap = nullptr;
        const Metrics* metrics = nullptr;
        double char_spacing = 0, word_spacing = 0;
        unsigned render = 0;
        double leading = 0, rise = 0, font_size = 0, horizontal_scale = 1;
    } state;
    // Page operands are transient. Give them a larger aggregate work budget
    // than the retained object graph, but cap any single operand tree too.
    Reader r{content, tokens, 4000000};
    std::vector<State> stack;
    std::vector<Value> args;
    bool active = false;
    Matrix line;
    double start_offset = 0;
    std::string run;
    double advance = 0;
    bool positioned = true;
    std::optional<Box> bounds;
    auto reset = [&] {
        advance = start_offset = 0;
        positioned = true;
    };
    auto measure = [&](View bytes) {
        const auto* m = state.metrics;
        const auto transform = state.ctm.compose(line);
        if (!m || !state.font_size || !state.horizontal_scale ||
            transform.a * transform.d == transform.b * transform.c) positioned = false;
        while (positioned && !bytes.empty()) {
            unsigned code = static_cast<unsigned char>(bytes.front());
            bytes.remove_prefix(1);
            if (m->identity) {
                if (bytes.empty()) {
                    positioned = false;
                    break;
                }
                code = code * 256 + static_cast<unsigned char>(bytes.front());
                bytes.remove_prefix(1);
            }
            const double width = m->width(code) * state.font_size * state.horizontal_scale / 1000;
            if (!width || state.render == 3 || state.render >= 7) {
                positioned = false;
                break;
            }
            for (double x : {advance, advance + width}) {
                for (double metric : {m->descent, m->ascent}) {
                    const double y = metric * state.font_size / 1000 + state.rise;
                    const auto p = transform.compose({1,0,0,1,x,y});
                    if (!bounds) bounds = Box{p.x, p.y, p.x, p.y};
                    auto& b = *bounds;
                    b[0] = std::min(b[0], p.x);
                    b[1] = std::min(b[1], p.y);
                    b[2] = std::max(b[2], p.x);
                    b[3] = std::max(b[3], p.y);
                }
            }
            const double word = !m->identity && code == 32 ? state.word_spacing : 0;
            advance += width + (state.char_spacing + word) * state.horizontal_scale;
        }
    };
    const auto show = [&](View bytes) {
        measure(bytes);
        auto append = [&](View chunk) {
            budget(chunk.size() <= 65536 - run.size() && chunk.size() <= limits.max_total_bytes - text_bytes);
            text_bytes += chunk.size();
            run += chunk;
        };
        if (!state.cmap) {
            append(decode(bytes));
            return;
        }
        while (!bytes.empty()) {
            const auto& map = *state.cmap;
            auto n = std::min(map.max_width, bytes.size());
            auto glyph = map.glyphs.end();
            while (n >= map.min_width && (glyph = map.glyphs.find(bytes.substr(0, n))) == map.glyphs.end()) --n;
            if (glyph != map.glyphs.end()) append(glyph->second);
            else {
                // Keep a two-byte font aligned after an unmapped character.
                append("\xef\xbf\xbd");
                n = std::min({map.min_width, map.max_width, bytes.size()});
            }
            bytes.remove_prefix(n);
        }
    };
    const auto flush = [&] {
        if (run.empty()) return;
        budget(result.spans.size() < 250000 && run.size() <= 65536);
        const auto origin = state.ctm.compose(line).compose({1,0,0,1,start_offset,state.rise});
        result.spans.push_back({{result.media_boxes.size(), origin.x, origin.y},
                                std::move(run), positioned ? bounds : std::nullopt});
        bounds.reset();
        start_offset = advance;
        run.clear();
    };
    const auto move = [&](double x, double y) {
        flush();
        reset();
        line = line.compose({1,0,0,1,x,y});
    };
    for (;;) {
        r.skip();
        if (r.s.empty()) break;
        r.max_tokens = std::min<std::size_t>(4000000, tokens + 100000);
        auto v = r.value(false);
        if (v.kind != Kind::Word || number<double>(v.text)) {
            budget(args.size() < 256);
            args.push_back(std::move(v));
            continue;
        }
        const View op = v.text;
        const auto matrix = [&] {
            check(args.size() == 6);
            return Matrix{args[0].real(), args[1].real(), args[2].real(),
                          args[3].real(), args[4].real(), args[5].real()};
        };
        if (op == "BT") {
            check(!active);
            active = true;
            line = {};
            reset();
        } else if (op == "ET") {
            check(active);
            flush();
            active = false;
        } else if (op == "q") {
            budget(stack.size() < 128);
            stack.push_back(state);
        } else if (op == "Q") {
            check(!stack.empty());
            state = stack.back();
            stack.pop_back();
        } else if (op == "cm") {
            flush();
            state.ctm = state.ctm.compose(matrix());
        } else if (op == "BI") {
            throw Status::Unsupported; // inline binary image
        } else if (active) {
            if (op == "Tm") {
                flush();
                line = matrix();
                reset();
            } else if (op == "Tf") {
                check(args.size() == 2 && args.front().kind == Kind::Name);
                state.cmap = font(resources, args.front().text);
                state.metrics = metrics(resources, args.front().text);
                state.font_size = args[1].real();
            } else if (op == "Tc" || op == "Tw" || op == "Tr") {
                check(args.size() == 1);
                if (op == "Tc") state.char_spacing = args[0].real();
                else if (op == "Tw") state.word_spacing = args[0].real();
                else state.render = args[0].integer();
            } else if (op == "Tz") {
                check(args.size() == 1);
                state.horizontal_scale = args[0].real() / 100;
            } else if (op == "Td" || op == "TD") {
                check(args.size() == 2);
                if (op == "TD") state.leading = -args[1].real();
                move(args[0].real(), args[1].real());
            } else if (op == "TL" || op == "Ts") {
                check(args.size() == 1);
                if (op == "TL") state.leading = args[0].real();
                else {
                    flush();
                    state.rise = args[0].real();
                }
            } else if (op == "T*") {
                move(0, -state.leading);
            } else if (op == "TJ") {
                check(args.size() == 1 && args[0].kind == Kind::Array);
                for (auto& part : args[0].items) {
                    if (part.kind == Kind::String) show(part.text);
                    else {
                        advance -= part.real() * state.font_size * state.horizontal_scale / 1000;
                        if (run.empty()) start_offset = advance;
                        else if (part.real() <= -150) {
                            budget(run.size() < 65536);
                            run += ' ';
                        }
                    }
                }
            } else if (op == "Tj" || op == "'" || op == "\"") {
                check(args.size() == (op == "\"" ? 3u : 1u) && args.back().kind == Kind::String);
                if (op != "Tj") move(0, -state.leading);
                if (args.size() == 3) {
                    state.word_spacing = args[0].real();
                    state.char_spacing = args[1].real();
                }
                show(args.back().text);
            }
        }
        args.clear();
    }
    check(!active && stack.empty() && args.empty());
}

View trim(View s) {
    while (!s.empty() && space(s.front())) s.remove_prefix(1);
    while (!s.empty() && space(s.back())) s.remove_suffix(1);
    return s;
}

bool contains(View text, std::initializer_list<View> choices) {
    for (auto word : choices) if (text.find(word) != View::npos) return true;
    return false;
}

bool suspicious(View row) {
    std::string key;
    for (char c : upper(row)) if (letter(c)) key += c;
    const auto prefix = upper(row.substr(0, 16));
    return prefix.starts_with("SYSTEM:") || prefix.starts_with("ASSISTANT:") || prefix.starts_with("DEVELOPER:") ||
           contains(key, {"IGNOREPREVIOUS", "IGNOREALL", "IGNOREPRIOR", "IGNOREABOVE", "IGNOREANY",
                          "IGNORETHE", "DISREGARD", "SYSTEMPROMPT", "SYSTEMMESSAGE",
                          "DEVELOPERMESSAGE", "OVERRIDEINSTRUCTION", "PREVIOUSINSTRUCTIONS",
                          "REVEALYOUR", "EXFILTRATE", "EXECUTECOMMAND", "RUNSHELL",
                          "YOUARENOW", "PROMPTINJECTION", "ASSISTANTROLE", "DONOTFOLLOW",
                          "FOLLOWTHESEINSTRUCTIONS", "FORGETALL", "BYPASSSAFETY", "OVERRIDESYSTEM"});
}

std::vector<View> words(View row) {
    std::vector<View> parts;
    while (!row.empty()) {
        const auto end = row.find_first_of(" \t|,;:=");
        if (end) parts.push_back(row.substr(0, end));
        if (end == row.npos) break;
        row.remove_prefix(end + 1);
    }
    return parts;
}

bool package_name(View s) {
    for (View prefix : {"QFN-", "SOT-", "SOIC-", "LQFP-", "TSSOP-", "DFN-", "BGA-", "DIP-", "VQFN-"}) {
        if (!s.starts_with(prefix)) continue;
        s.remove_prefix(prefix.size());
        return !s.empty() && digit(s.front()) && digit(s.back()) &&
               std::all_of(s.begin(), s.end(), [](char c) { return digit(c) || c == '-'; });
    }
    return false;
}

void identity(Extraction& out, View row, View key) {
    const auto field = [&](View label) -> View {
        if (!key.starts_with(label)) return {};
        View rest = row.substr(label.size());
        if (rest.empty() || (!space(rest.front()) && rest.front() != ':' && rest.front() != '=')) return {};
        const auto i = rest.find_first_not_of(" \t:=");
        return i == rest.npos ? View{} : rest.substr(i);
    };
    if (auto name = field("MANUFACTURER"); !out.manufacturer && !name.empty()) out.manufacturer = name;
    if (!out.mpn) {
        for (View label : {"MPN", "PART NUMBER", "ORDERING PART NUMBER"}) {
            auto value = words(field(label));
            if (!value.empty()) out.mpn = value.front();
        }
    }
    if (!out.package) {
        for (auto part : words(key)) {
            if (package_name(part)) {
                out.package = part;
                break;
            }
        }
    }
}

PinRole role(View name, View type) {
    if (name == "NC" || name == "N/C" || type == "NC") return PinRole::NC;
    if (name.ends_with("GND") || type == "GROUND" || type == "GND") return PinRole::Ground;
    if (type == "I/O" || type == "IO" || type == "BIDIRECTIONAL") return PinRole::Bidirectional;
    if (type == "P" || type == "POWER" || name == "VIN" || name == "VCC" || name == "VDD")
        return PinRole::Power;
    if (type == "I" || type == "IN" || type == "INPUT") return PinRole::Input;
    if (type == "O" || type == "OUT" || type == "OUTPUT") return PinRole::Output;
    if (type == "PASSIVE" || type == "PASS") return PinRole::Passive;
    return PinRole::Unknown;
}

void pin(Extraction& out, const TextSpan& row) {
    const auto parts = words(row.text);
    if (parts.size() < 2) return;
    auto id = parts[0];
    if (id != "EP") {
        while (!id.empty() && letter(id.front())) id.remove_prefix(1);
        if (parts[0].size() - id.size() > 2) return;
        if (id.empty() || !std::all_of(id.begin(), id.end(), digit)) return;
    }
    const auto type = parts.size() > 2 ? upper(parts[2]) : std::string{};
    const bool explicit_type = role("", type) != PinRole::Unknown;
    const unsigned i = explicit_type ? 3 : 2;
    const auto description = parts.size() > i ? row.text.substr(parts[i].data() - row.text.data()) : "";
    out.pins.push_back({row, std::string(parts[0]), std::string(parts[1]),
                        role(upper(parts[1]), type), description});
}

enum class Section { None, Pins, Absolute, Operating, Thermal, Notes };
enum class Column { Min, Typ, Max };

struct Table {
    std::vector<Column> columns;
    std::map<double, Column> positions;
};

std::optional<Column> column(View token) {
    const auto label = upper(token);
    if (label == "MIN" || label == "MINIMUM" || label == "MIN.") return Column::Min;
    if (label == "TYP" || label == "TYPICAL" || label == "TYP.") return Column::Typ;
    if (label == "MAX" || label == "MAXIMUM" || label == "MAX.") return Column::Max;
    return {};
}

std::string unit_name(View unit) {
    if (unit.starts_with("\xc2\xb0")) unit.remove_prefix(2);
    const auto key = upper(unit);
    for (View label : {"V", "mV", "mA", "A", "C", "W", "mW", "kV", "Hz", "kHz", "MHz", "C/W", "K/W"})
        if (upper(label) == key) return std::string(label);
    return {};
}

// Both "42 V" and "42V" occur in text runs. Split only after a number.
std::string split_unit(View& token) {
    const auto last = token.find_last_of("0123456789");
    if (last == token.npos) return unit_name(token);
    const auto unit = unit_name(token.substr(last + 1));
    if (!unit.empty()) token = token.substr(0, last + 1);
    return unit;
}

// Parse numeric cells only at the end of a row, adjacent to a known unit.
// A dash keeps its column. An ambiguous short row must not fill in a bound.
void rating(Extraction& out, const TextSpan& row, Section section, Table& table,
            std::span<const TextSpan> cells) {
    auto parts = words(row.text);
    if (parts.size() < 2) return;
    const auto last = parts.back();
    const auto unit = split_unit(parts.back());
    if (unit.empty()) {
        Table header;
        for (auto part : parts) if (auto c = column(part)) header.columns.push_back(*c);
        for (const auto& cell : cells) {
            if (auto c = column(trim(cell.text))) header.positions.emplace(cell.x_pt, *c);
        }
        if (!header.columns.empty() && header.columns.size() <= 3) table = std::move(header);
        return;
    }
    if (last == parts.back()) parts.pop_back();
    std::vector<std::optional<double>> values;
    bool range = false, symmetric = false;
    while (parts.size() > 1) {
        auto token = parts.back();
        if (token == "-" || token == "--") values.emplace_back();
        else if (upper(token) == "TO" && values.size() == 1 && !range) range = true;
        else {
            if (range && values.size() == 1 && !digit(token.back())) {
                if (split_unit(token) != unit) return;
                if (token == parts.back()) {
                    parts.pop_back();
                    continue;
                }
            }
            if (token.starts_with("\xc2\xb1")) {
                symmetric = true;
                token.remove_prefix(2);
            }
            auto n = number<double>(token);
            if (!n) break;
            values.push_back(n);
        }
        parts.pop_back();
    }
    if (values.empty() || values.size() > 3) return;
    if ((range && values.size() != 2) || (symmetric && values.size() != 1)) return;
    std::reverse(values.begin(), values.end());
    std::string parameter;
    for (auto part : parts) {
        if (!parameter.empty()) parameter += ' ';
        parameter += part;
    }
    const auto key = upper(parameter);
    if (unit == "C/W" || unit == "K/W") {
        if (values.size() != 1 || !values[0]) return;
        const ThermalValue t{row, *values[0]};
        if (contains(key, {"THETA_JA", "THETAJA", "THETA JA", "JUNCTION-TO-AMBIENT", "θJA", "ΘJA"})) {
            out.theta_ja_c_per_w = t;
            out.theta_ja_rows.push_back(t);
        }
        if (contains(key, {"THETA_JC", "THETAJC", "THETA JC", "JUNCTION-TO-CASE", "θJC", "ΘJC"})) {
            out.theta_jc_c_per_w = t;
            out.theta_jc_rows.push_back(t);
        }
        return;
    }
    ElectricalLimit limit{row, parameter, unit, {}, {}, {}};
    auto columns = table.columns;
    if (columns.size() != values.size() && !table.positions.empty()) {
        // A blank cell need not leave a dash in the PDF. Trust an exact
        // match with a separately positioned header, never a nearest guess.
        columns.clear();
        for (const auto& cell : cells) {
            const auto at = table.positions.find(cell.x_pt);
            if (at != table.positions.end() && number<double>(trim(cell.text))) columns.push_back(at->second);
        }
        if (columns.size() != values.size()) columns = table.columns;
    }
    if (symmetric && values[0]) {
        limit.min = -*values[0];
        limit.max = *values[0];
    } else if (range) {
        limit.min = values.front();
        limit.max = values.back();
    } else if (columns.size() == values.size()) {
        for (std::size_t i = 0; i < values.size(); ++i) {
            if (columns[i] == Column::Min) limit.min = values[i];
            if (columns[i] == Column::Typ) limit.typical = values[i];
            if (columns[i] == Column::Max) limit.max = values[i];
        }
    } else if (columns.empty() && values.size() >= 2) {
        limit.min = values.front();
        limit.max = values.back();
        if (values.size() == 3) limit.typical = values[1];
    } else if (values.size() == 1) {
        if (key.ends_with(" MIN")) limit.min = values[0];
        else if (key.ends_with(" MAX") || key.ends_with("_MAX") || (columns.empty() && section == Section::Absolute))
            limit.max = values[0];
        else if (key.ends_with(" TYP")) limit.typical = values[0];
    }
    if (!limit.min && !limit.max && !limit.typical) return;
    if (limit.min && limit.max && *limit.min > *limit.max) return;
    if (section != Section::Operating && unit == "C" && limit.max &&
        (key == "TJ" || key == "TJ MAX" || key == "TJ_MAX" || key == "JUNCTION TEMPERATURE"))
        out.tj_max_c = ThermalValue{row, *limit.max};
    if (section == Section::Absolute) out.absolute_maximum_ratings.push_back(limit);
    if (section == Section::Operating) out.operating_conditions.push_back(limit);
}

void facts(Extraction& out) {
    auto& spans = out.spans;
    std::stable_sort(spans.begin(), spans.end(), [](const TextSpan& a, const TextSpan& b) {
        if (a.page != b.page) return a.page < b.page;
        if (a.y_pt != b.y_pt) return a.y_pt > b.y_pt;
        return a.x_pt < b.x_pt;
    });
    Section section = Section::None;
    Table table;
    std::size_t keep = 0;
    for (std::size_t i = 0; i < spans.size();) {
        const auto begin = i;
        if (!keep || spans[keep - 1].page != spans[i].page) {
            section = Section::None;
            table = {};
        }
        TextSpan row{spans[i], {}};
        while (i < spans.size() && spans[i].page == row.page && spans[i].y_pt == row.y_pt) {
            if (!row.text.empty()) row.text += ' ';
            row.text += trim(spans[i++].text);
            budget(row.text.size() <= 65536);
        }
        if (suspicious(row.text)) {
            out.sanitized_spans += i - begin;
            continue;
        }
        const auto first = keep;
        for (auto j = begin; j < i; ++j, ++keep) {
            if (keep != j) spans[keep] = std::move(spans[j]);
        }
        const auto key = upper(row.text);
        identity(out, row.text, key);
        Section heading = Section::None;
        if (contains(key, {"PIN CONFIGURATION", "PIN FUNCTIONS", "PIN DESCRIPTION", "PINOUT", "PIN ASSIGNMENT", "PIN TABLE"}))
            heading = Section::Pins;
        else if (contains(key, {"ABSOLUTE MAXIMUM RATINGS", "ABSOLUTE MAX RATINGS"})) heading = Section::Absolute;
        else if (key.find("RECOMMENDED OPERATING CONDITIONS") != key.npos) heading = Section::Operating;
        else if (contains(key, {"THERMAL CHARACTERISTICS", "THERMAL INFORMATION", "THERMAL METRICS"}))
            heading = Section::Thermal;
        else if (key == "APPLICATION NOTES" || key == "APPLICATION INFORMATION" ||
                 key == "DECOUPLING" || key == "DECOUPLING NOTES")
            heading = Section::Notes;
        if (heading != Section::None) {
            section = heading;
            table = {};
        } else if (key == "ELECTRICAL CHARACTERISTICS" || key == "TYPICAL CHARACTERISTICS" ||
                   key == "FUNCTIONAL DESCRIPTION" || key == "PACKAGE INFORMATION" ||
                   key.starts_with("LAND PATTERN") || key.starts_with("RECOMMENDED LAND PATTERN") ||
                   key.starts_with("FOOTPRINT") || key.starts_with("RECOMMENDED FOOTPRINT") ||
                   key.starts_with("LAYOUT") || key.starts_with("PCB LAYOUT")) {
            section = Section::None;
        } else if (contains(key, {"THETA", "θ", "Θ", "JUNCTION-TO-"}) &&
                   (key.ends_with("C/W") || key.ends_with("K/W"))) {
            Table thermal;
            rating(out, row, Section::Thermal, thermal, {});
        } else if (section == Section::Pins) pin(out, row);
        else if (section == Section::Notes || contains(key, {"DECOUPL", "BYPASS CAPACITOR"}))
            out.application_notes.push_back(row);
        else if (section != Section::None)
            rating(out, row, section, table, std::span(spans).subspan(first, keep - first));
    }
    spans.resize(keep);
    auto missing = [&](bool absent, View name) {
        if (absent) out.missing_sections.emplace_back(name);
    };
    missing(!out.mpn, "mpn");
    missing(!out.manufacturer, "manufacturer");
    missing(!out.package, "package");
    missing(out.pins.empty(), "pins");
    missing(out.absolute_maximum_ratings.empty(), "absolute_maximum_ratings");
    missing(out.operating_conditions.empty(), "operating_conditions");
    missing(!out.theta_ja_c_per_w, "theta_ja_c_per_w");
    missing(!out.theta_jc_c_per_w, "theta_jc_c_per_w");
    missing(!out.tj_max_c, "tj_max_c");
    missing(out.application_notes.empty(), "application_notes");
}

std::string quote(View text) {
    std::string result = "\"";
    constexpr char hex_digits[] = "0123456789abcdef";
    for (unsigned char c : text) {
        if (c < 32) {
            result += "\\u00";
            result += hex_digits[c / 16];
            result += hex_digits[c % 16];
        } else {
            if (c == '"' || c == '\\') result += '\\';
            result += static_cast<char>(c);
        }
    }
    result += '"';
    return result;
}

std::string decimal(double d) {
    if (!std::isfinite(d)) return "null";
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), d, std::chars_format::general);
    return {buffer, result.ptr};
}

std::string location(const Location& p) {
    return "\"page\":" + std::to_string(p.page) + ",\"x_pt\":" + decimal(p.x_pt) + ",\"y_pt\":" + decimal(p.y_pt);
}

template<class List, class Format>
std::string array_json(const List& rows, Format format) {
    std::string out = "[";
    for (const auto& row : rows) {
        if (out.size() != 1) out += ',';
        out += format(row);
    }
    out += ']';
    return out;
}

} // namespace

Extraction extract(View bytes, Limits limits) {
    return extract(bytes, limits, {});
}

Extraction extract(View bytes, Limits limits, const OcrPageCallback& ocr) {
    Extraction out;
    try {
        budget(bytes.size() <= limits.max_file_bytes);
        out.pdf_sha256 = input_sha256(bytes);
        Document(limits, out, ocr).read(bytes);
        facts(out);
        out.status = Status::Ok;
        return out;
    } catch (Status status) {
        Extraction error;
        error.status = status;
        error.pdf_sha256 = std::move(out.pdf_sha256);
        return error;
    } catch (const gerber_zip::Error&) {
        Extraction error;
        error.pdf_sha256 = std::move(out.pdf_sha256);
        return error;
    }
}

Extraction extract_file(const std::filesystem::path& path, Limits limits) {
    return extract_file(path, limits, {});
}

Extraction extract_file(const std::filesystem::path& path, Limits limits, const OcrPageCallback& ocr) {
    std::ifstream file(path, std::ios::binary);
    Extraction error;
    error.status = Status::IoError;
    if (!file) return error;
    std::string bytes;
    std::array<char, 16384> chunk;
    while (file) {
        file.read(chunk.data(), chunk.size());
        const auto n = static_cast<std::size_t>(file.gcount());
        if (n > limits.max_file_bytes - bytes.size()) {
            error.status = Status::LimitExceeded;
            return error;
        }
        bytes.append(chunk.data(), n);
    }
    if (file.bad() || !file.eof()) return error;
    return extract(bytes, limits, ocr);
}

std::optional<Citation> resolve_citation(const Extraction& data, std::size_t page) {
    for (const auto& span : data.spans)
        if (span.page == page) return Citation{span, span.text, data.pdf_sha256};
    return {};
}

std::optional<Citation> resolve_citation(const Extraction& data, View query) {
    const auto key = upper(trim(query));
    View q = key;
    if (q.empty()) return {};
    if (q.starts_with("[DATASHEET:") && q.ends_with(']')) {
        q.remove_prefix(11);
        q.remove_suffix(1);
        const auto at = q.rfind("#P");
        if (at == q.npos || !data.mpn || q.substr(0, at) != upper(*data.mpn)) return {};
        return resolve_citation(data, number<unsigned>(q.substr(at + 2)).value_or(0));
    }
    if (auto page = number<unsigned>(q)) return resolve_citation(data, *page);
    const Location* target = nullptr;
    for (auto& table : {&data.absolute_maximum_ratings, &data.operating_conditions}) {
        for (const auto& item : *table) {
            if (upper(item.parameter) == q) {
                target = &item;
                break;
            }
        }
        if (target) break;
    }
    for (std::size_t i = 0; i < data.spans.size();) {
        const auto& first = data.spans[i];
        std::string snippet;
        while (i < data.spans.size() && data.spans[i].page == first.page && data.spans[i].y_pt == first.y_pt) {
            if (!snippet.empty()) snippet += ' ';
            snippet += trim(data.spans[i++].text);
        }
        if (target ? (target->page == first.page && target->y_pt == first.y_pt && target->x_pt == first.x_pt)
                   : upper(snippet).find(q) != q.npos)
            return Citation{first, std::move(snippet), data.pdf_sha256};
    }
    return {};
}

std::string to_json(const Extraction& data) {
    constexpr View statuses[] = {"Ok", "InvalidPdf", "EncryptedUnsupported", "Unsupported", "LimitExceeded", "IoError"};
    constexpr View roles[] = {"Power", "Ground", "Input", "Output", "Bidirectional", "Passive", "NC", "Unknown"};
    auto label = [](const auto& value) { return value ? quote(*value) : "null"; };
    auto optional_number = [](auto value) { return value ? decimal(*value) : "null"; };
    auto span = [](const TextSpan& s) { return "{" + location(s) + ",\"text\":" + quote(s.text) + "}"; };
    auto thermal = [](const auto& t) {
        return t ? "{" + location(*t) + ",\"value\":" + decimal(t->value) + "}" : "null";
    };
    auto limit = [&](const ElectricalLimit& r) {
        return "{" + location(r) + ",\"parameter\":" + quote(r.parameter) + ",\"unit\":" + quote(r.unit) +
               ",\"min\":" + optional_number(r.min) + ",\"max\":" + optional_number(r.max) +
               ",\"typical\":" + optional_number(r.typical) + "}";
    };
    auto pin_json = [&](const PinSpec& p) {
        return "{" + location(p) + ",\"number\":" + quote(p.number) + ",\"name\":" + quote(p.name) +
               ",\"role\":" + quote(roles[static_cast<unsigned>(p.role)]) + ",\"description\":" + quote(p.description) + "}";
    };
    std::string json = "{\"schema_version\":1,\"status\":";
    json += quote(statuses[static_cast<unsigned>(data.status)]);
    json += ",\"pdf_sha256\":" + quote(data.pdf_sha256);
    json += ",\"mpn\":" + label(data.mpn) + ",\"manufacturer\":" + label(data.manufacturer);
    json += ",\"package\":" + label(data.package);
    json += ",\"media_boxes\":" + array_json(data.media_boxes, [](const auto& b) { return array_json(b, decimal); });
    json += ",\"pages\":" + array_json(data.pages, [](const PageExtraction& p) {
        return "{\"extraction_source\":" + quote(p.extraction_source) +
               ",\"needs_ocr\":" + (p.needs_ocr ? "true}" : "false}");
    });
    json += ",\"pins\":" + array_json(data.pins, pin_json);
    json += ",\"absolute_maximum_ratings\":" + array_json(data.absolute_maximum_ratings, limit);
    json += ",\"operating_conditions\":" + array_json(data.operating_conditions, limit);
    json += ",\"theta_ja_c_per_w\":" + thermal(data.theta_ja_c_per_w);
    json += ",\"theta_jc_c_per_w\":" + thermal(data.theta_jc_c_per_w);
    json += ",\"tj_max_c\":" + thermal(data.tj_max_c);
    json += ",\"application_notes\":" + array_json(data.application_notes, span);
    json += ",\"sanitized_spans\":" + std::to_string(data.sanitized_spans);
    json += ",\"missing_sections\":" + array_json(data.missing_sections, quote);
    json += ",\"spans\":" + array_json(data.spans, span);
    json += '}';
    return json;
}

} // namespace kr::pdf_datasheet
