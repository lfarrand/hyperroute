// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/native_pdf_datasheet.hpp"

#include "gerber_zip.hpp"
#include "kr/input_sha256.hpp"

#include <algorithm>
#include <charconv>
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
    const auto r = std::from_chars(token.data(), end, n);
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

struct Document {
    Limits limits;
    Extraction& result;
    std::map<Id, Object> objects;
    std::set<Id> visited;
    std::size_t tokens = 0, decoded = 0, streams = 0;
    unsigned blocks = 0;

    Document(Limits l, Extraction& out) : limits(l), result(out) {}

    const Object& object(const Value& ref) const {
        auto it = objects.find(ref.id);
        check(ref.kind == Kind::Ref && it != objects.end());
        return it->second;
    }
    const Value& deref(const Value& v) const {
        return v.kind == Kind::Ref ? object(v).value : v;
    }

    void read(View bytes) {
        check(bytes.size() >= 9 && bytes.starts_with("%PDF-1.") && space(bytes[8]));
        check(bytes[7] >= '4' && bytes[7] <= '7', Status::Unsupported);
        while (!bytes.empty() && space(bytes.back())) bytes.remove_suffix(1);
        check(bytes.ends_with("%%EOF"));
        bytes.remove_suffix(5);
        const auto start = bytes.rfind("startxref");
        check(start != View::npos);
        Reader footer{bytes.substr(start + 9), tokens};
        const auto offset = footer.integer();
        footer.skip();
        check(footer.s.empty() && offset < start);
        Reader xref{bytes.substr(offset, start - offset), tokens};
        if (xref.word() != "xref") {
            // Xref streams can also carry the document encryption dictionary.
            xref.integer();
            check(xref.word() == "obj");
            const auto dict = xref.value();
            check(dict.get("Type").name("XRef"));
            throw dict.find("Encrypt") ? Status::EncryptedUnsupported : Status::Unsupported;
        }
        std::map<std::size_t, Id> offsets;
        std::set<unsigned> ids;
        for (;;) {
            xref.skip();
            if (xref.eat("trailer")) break;
            const auto first = xref.integer();
            const auto count = xref.integer();
            budget(count > 0 && count <= 200000 - ids.size());
            check(first <= std::numeric_limits<unsigned>::max() - count);
            for (unsigned i = 0; i < count; ++i) {
                const auto at = xref.integer();
                const auto generation = xref.integer();
                const auto flag = xref.word();
                check(ids.insert(first + i).second && generation <= 65535);
                if (flag == "f") continue;
                check(flag == "n" && first + i && at < offset &&
                      offsets.emplace(at, Id{first + i, generation}).second);
            }
        }
        const auto trailer = xref.value();
        xref.skip();
        check(trailer.kind == Kind::Dict && xref.s.empty());
        check(!trailer.find("Encrypt"), Status::EncryptedUnsupported);
        check(!trailer.find("Prev") && !trailer.find("XRefStm"), Status::Unsupported);
        check(!ids.empty() && *ids.rbegin() < trailer.get("Size").integer());
        for (auto it = offsets.begin(); it != offsets.end(); ++it) {
            auto next = std::next(it);
            const auto end = next == offsets.end() ? offset : next->first;
            Reader r{bytes.substr(it->first, end - it->first), tokens};
            check(r.integer() == it->second.first && r.integer() == it->second.second && r.word() == "obj");
            auto value = r.value();
            r.skip();
            std::optional<View> stream;
            if (r.eat("stream")) {
                check(value.kind == Kind::Dict && (r.eat("\r\n") || r.eat("\n")));
                stream = r.s;
            } else {
                check(r.word() == "endobj");
                r.skip();
                check(r.s.empty());
            }
            objects.emplace(it->second, Object{std::move(value), stream});
        }
        // Forward length references are now resolvable. Validate each extent
        // once, even if the same stream is used on thousands of pages.
        for (auto& entry : objects) {
            auto& obj = entry.second;
            if (!obj.stream) continue;
            const auto length = deref(obj.value.get("Length")).integer();
            check(length <= obj.stream->size());
            Reader end{obj.stream->substr(length), tokens};
            check(end.word() == "endstream" && end.word() == "endobj");
            end.skip();
            check(end.s.empty());
            obj.stream = obj.stream->substr(0, length);
        }
        const auto& root = object(trailer.get("Root")).value;
        check(root.get("Type").name("Catalog"));
        pages(root.get("Pages"), nullptr, 0);
        check(!result.media_boxes.empty());
    }

    void append(const Value& ref, std::string& content) {
        budget(++streams <= 65536);
        const auto& obj = object(ref);
        const auto& dict = obj.value;
        check(obj.stream.has_value());
        const View data = *obj.stream;
        const auto cap = std::min(limits.max_stream_bytes, limits.max_total_bytes - decoded);
        if (const auto* filter = dict.find("Filter")) {
            const auto& f = deref(*filter);
            check(f.name("FlateDecode") || (f.kind == Kind::Array && f.items.size() == 1 &&
                  f.items.front().name("FlateDecode")), Status::Unsupported);
            if (const auto* p = dict.find("DecodeParms")) {
                const auto& params = deref(*p);
                const auto& value = params.kind == Kind::Array && params.items.size() == 1 ?
                                    deref(params.items.front()) : params;
                check(value.kind == Kind::Dict || value.text == "null", Status::Unsupported);
                const auto* predictor = value.find("Predictor");
                check(!predictor || predictor->integer() == 1, Status::Unsupported);
            }
            auto plain = flate(data, cap, blocks);
            decoded += plain.size();
            content += plain;
        } else {
            budget(data.size() <= cap);
            decoded += data.size();
            content += data;
        }
        content += '\n';
    }

    void pages(const Value& ref, const Value* box, unsigned depth) {
        budget(depth <= 64);
        check(visited.insert(ref.id).second);
        const auto& node = object(ref).value;
        if (const auto* own = node.find("MediaBox")) box = &deref(*own);
        if (node.get("Type").name("Pages")) {
            const auto& kids = deref(node.get("Kids"));
            const auto before = result.media_boxes.size();
            check(kids.kind == Kind::Array);
            for (auto& child : kids.items) pages(child, box, depth + 1);
            check(result.media_boxes.size() - before == deref(node.get("Count")).integer());
            return;
        }
        check(depth && node.get("Type").name("Page") && box && box->items.size() == 4);
        budget(result.media_boxes.size() < limits.max_pages);
        auto& points = result.media_boxes.emplace_back();
        for (unsigned i = 0; i < 4; ++i) points[i] = deref(box->items[i]).real();
        check(points[2] > points[0] && points[3] > points[1]);
        if (const auto* c = node.find("Contents")) {
            std::string content;
            const auto& v = deref(*c);
            if (v.kind == Kind::Array) {
                for (auto& stream : v.items) append(stream, content);
            } else append(*c, content);
            text(content);
        }
    }

    void text(View content);
};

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
std::string decode(View bytes) {
    std::string out;
    const bool wide = bytes.starts_with("\xfe\xff");
    if (wide) bytes.remove_prefix(2);
    while (!bytes.empty()) {
        unsigned c = static_cast<unsigned char>(bytes.front());
        bytes.remove_prefix(1);
        if (wide) {
            check(!bytes.empty());
            c = c * 256 + static_cast<unsigned char>(bytes.front());
            bytes.remove_prefix(1);
        }
        if (c == 0x2212 || c == 0x2013 || c == 0x96) c = '-';
        if (c < 32 || c == 0xa0 || (c >= 0xd800 && c <= 0xdfff)) c = ' ';
        if (c < 128) out += static_cast<char>(c);
        else {
            if (c >= 2048) {
                out += static_cast<char>(0xe0 | (c >> 12));
                out += static_cast<char>(0x80 | ((c >> 6) & 63));
            } else out += static_cast<char>(0xc0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 63));
        }
    }
    return out;
}

void Document::text(View content) {
    struct State {
        Matrix ctm;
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
    const auto flush = [&] {
        if (run.empty()) return;
        budget(result.spans.size() < 250000 && run.size() <= 65536);
        const auto origin = state.ctm.compose(line).compose({1,0,0,1,start_offset,state.rise});
        result.spans.push_back({{result.media_boxes.size(), origin.x, origin.y}, std::move(run)});
        run.clear();
    };
    const auto move = [&](double x, double y) {
        flush();
        start_offset = 0;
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
            start_offset = 0;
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
                start_offset = 0;
            } else if (op == "Tf") {
                check(args.size() == 2 && args.front().kind == Kind::Name);
                state.font_size = args[1].real();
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
                    if (part.kind == Kind::String) run += decode(part.text);
                    else if (run.empty()) start_offset -= part.real() * state.font_size * state.horizontal_scale / 1000;
                    else if (part.real() <= -150) run += ' ';
                }
            } else if (op == "Tj" || op == "'" || op == "\"") {
                check(args.size() == (op == "\"" ? 3u : 1u) && args.back().kind == Kind::String);
                if (op != "Tj") move(0, -state.leading);
                run += decode(args.back().text);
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
        if (contains(key, {"THETA_JA", "THETAJA", "THETA JA", "JUNCTION-TO-AMBIENT", "θJA", "ΘJA"}))
            out.theta_ja_c_per_w = t;
        if (contains(key, {"THETA_JC", "THETAJC", "THETA JC", "JUNCTION-TO-CASE", "θJC", "ΘJC"}))
            out.theta_jc_c_per_w = t;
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
        if (contains(key, {"PIN CONFIGURATION", "PIN FUNCTIONS", "PIN DESCRIPTION", "PINOUT", "PIN ASSIGNMENT"}))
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
                   key == "FUNCTIONAL DESCRIPTION" || key == "PACKAGE INFORMATION") {
            section = Section::None;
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
    Extraction out;
    try {
        budget(bytes.size() <= limits.max_file_bytes);
        out.pdf_sha256 = input_sha256(bytes);
        Document(limits, out).read(bytes);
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
    return extract(bytes, limits);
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
