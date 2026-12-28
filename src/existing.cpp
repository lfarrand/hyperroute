// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Existing copper for incremental routing: what it connects, and what is removed. See existing.hpp.
#include "existing.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <utility>

#include "kr/via_spans.hpp"
#include "obstacles.hpp"

namespace kr::detail {

namespace {

bool finite_pt(Vec2 p) { return std::isfinite(p.x) && std::isfinite(p.y); }

bool pad_on_layer(const LayerShape& c, int layer) { return c.layer == -1 || c.layer == layer; }

bool pad_origin_on_layer_copper(const Pad& pad, int layer) {
    for (const auto& c : pad.copper)
        if (pad_on_layer(c, layer) && dist_point_shape(pad.pos, c.shape) <= kZeroGap) return true;
    return false;
}

bool valid_via_padstack(const Board& b, const FixedVia& v) {
    return v.padstack >= 0 && static_cast<std::size_t>(v.padstack) < b.vias.size();
}

bool editable(const FixedWire& w, std::size_t i, const std::vector<uint8_t>& mask) {
    return !w.locked && (mask.empty() || (i < mask.size() && mask[i]));
}

bool via_spans(const Board& b, const FixedVia& v, int layer) {
    if (!valid_via_padstack(b, v) && v.layer_from < 0 && v.layer_to < 0) return false;
    return via_touches_layer(effective_via_span(b, v), layer);
}

double via_r(const Board& b, const FixedVia& v) {
    return valid_via_padstack(b, v) ? b.vias[static_cast<std::size_t>(v.padstack)].diameter / 2 : 0.0;
}

bool touch_seg_seg(const ExistingSeg& s, const ExistingSeg& t) {
    return s.layer == t.layer &&
           shapes_connect(Shape::capsule(s.a, s.b, s.width * 0.5), Shape::capsule(t.a, t.b, t.width * 0.5));
}

bool touch_seg_pad(const ExistingSeg& s, const Pad& p) {
    const Shape seg = Shape::capsule(s.a, s.b, s.width * 0.5);
    for (const auto& c : p.copper)
        if (pad_on_layer(c, s.layer) && shapes_connect(seg, c.shape)) return true;
    return false;
}

bool touch_seg_via(const Board& b, const ExistingSeg& s, const FixedVia& v) {
    return via_spans(b, v, s.layer) &&
           shapes_connect(Shape::capsule(s.a, s.b, s.width * 0.5), Shape::circle(v.pos, via_r(b, v)));
}

bool touch_via_pad(const Board& b, const FixedVia& v, const Pad& p) {
    const Shape via = Shape::circle(v.pos, via_r(b, v));
    for (const auto& c : p.copper) {
        const bool spans = c.layer == -1 || via_spans(b, v, c.layer);
        if (spans && shapes_connect(via, c.shape)) return true;
    }
    return false;
}

bool touch_via_via(const Board& b, const FixedVia& v, const FixedVia& w) {
    if ((!valid_via_padstack(b, v) && v.layer_from < 0 && v.layer_to < 0) ||
        (!valid_via_padstack(b, w) && w.layer_from < 0 && w.layer_to < 0))
        return false;
    const bool share = spans_overlap(effective_via_span(b, v), effective_via_span(b, w));
    return share && shapes_connect(Shape::circle(v.pos, via_r(b, v)), Shape::circle(w.pos, via_r(b, w)));
}

bool touch_pad_pad(const Pad& p, const Pad& q) {
    for (const auto& c : p.copper)
        for (const auto& d : q.copper) {
            const bool share = c.layer == -1 || d.layer == -1 || c.layer == d.layer;
            if (share && shapes_connect(c.shape, d.shape)) return true;
        }
    return false;
}


struct UnionFind {
    std::vector<int> parent;
    explicit UnionFind(std::size_t n) : parent(n) { std::iota(parent.begin(), parent.end(), 0); }
    int find(int a) {
        while (parent[a] != a) a = parent[a] = parent[parent[a]];
        return a;
    }
    void unite(int a, int b) {
        a = find(a);
        b = find(b);
        if (a != b) parent[std::max(a, b)] = std::min(a, b);
    }
};

constexpr std::size_t kMaxRegexLen = 256;
constexpr std::size_t kMaxNfaStates = 2048;
constexpr int kMaxRegexDepth = 32;
constexpr int kMaxRegexRepeat = 64;

bool is_regex_pattern(const std::string& pat, std::string& body) {
    if (pat.size() >= 3 && pat.compare(0, 3, "re:") == 0) {
        body = pat.substr(3);
        return true;
    }
    if (pat.size() >= 6 && pat.compare(0, 6, "regex:") == 0) {
        body = pat.substr(6);
        return true;
    }
    return false;
}

// Guaranteed linear-time O(|states| * |text|) Thompson NFA regex engine (zero backtracking,
// immune to exponential ReDoS patterns such as `(a|aa)+$` and `(a+)+$`).
struct CharBitmap {
    std::array<uint64_t, 4> bits{0, 0, 0, 0};

    void set(unsigned char c) { bits[c >> 6] |= (uint64_t{1} << (c & 63)); }
    bool test(unsigned char c) const { return (bits[c >> 6] & (uint64_t{1} << (c & 63))) != 0; }
    void invert() {
        for (auto& w : bits) w = ~w;
    }
    void set_char(unsigned char c, bool case_sensitive) {
        set(c);
        if (!case_sensitive) {
            set(static_cast<unsigned char>(std::tolower(c)));
            set(static_cast<unsigned char>(std::toupper(c)));
        }
    }
    void set_range(unsigned char lo, unsigned char hi, bool case_sensitive) {
        for (int c = lo; c <= hi; ++c) set_char(static_cast<unsigned char>(c), case_sensitive);
    }
    void set_escape_class(char code) {
        for (int i = 0; i < 256; ++i) {
            const auto ch = static_cast<unsigned char>(i);
            bool hit = false;
            if (code == 'd' || code == 'D') hit = std::isdigit(ch) != 0;
            else if (code == 'w' || code == 'W') hit = std::isalnum(ch) != 0 || ch == '_';
            else if (code == 's' || code == 'S') hit = std::isspace(ch) != 0;
            if (code == 'D' || code == 'W' || code == 'S') hit = !hit;
            if (hit) set(ch);
        }
    }
};

bool is_word_char(unsigned char ch) { return std::isalnum(ch) != 0 || ch == '_'; }

struct NfaState {
    enum class Op : uint8_t { Split, Match, Any, Class, StartAnchor, EndAnchor, WordBoundary, NotWordBoundary };
    Op op = Op::Split;
    int out1 = -1;
    int out2 = -1;
    CharBitmap cls;
};

struct NfaFrag {
    int start = -1;
    std::vector<std::pair<int, int>> dangling;
};

struct ThompsonNfa {
    std::vector<NfaState> states;
    int start = -1;
    int match_state = -1;

    int add_state(const NfaState& s, std::string& err) {
        if (states.size() >= kMaxNfaStates) {
            err = "regex exceeds maximum NFA state limit";
            return -1;
        }
        const int id = static_cast<int>(states.size());
        states.push_back(s);
        return id;
    }

    void patch(const std::vector<std::pair<int, int>>& list, int target) {
        for (const auto& [sid, slot] : list) {
            if (slot == 1) states[static_cast<std::size_t>(sid)].out1 = target;
            else states[static_cast<std::size_t>(sid)].out2 = target;
        }
    }

    bool full_match(const std::string& text) const {
        if (start < 0 || match_state < 0) return false;
        const std::size_t n = states.size();
        std::vector<int> mark(n, 0);
        int stamp = 0;
        std::vector<int> cur, next, stack;
        cur.reserve(n);
        next.reserve(n);
        stack.reserve(n);

        auto add_closure = [&](const std::vector<int>& seeds, std::size_t pos, std::vector<int>& out) {
            out.clear();
            ++stamp;
            stack.clear();
            const bool prev_word = pos > 0 && is_word_char(static_cast<unsigned char>(text[pos - 1]));
            const bool next_word = pos < text.size() && is_word_char(static_cast<unsigned char>(text[pos]));
            const bool at_boundary = (prev_word != next_word);
            for (int s : seeds)
                if (s >= 0 && mark[static_cast<std::size_t>(s)] != stamp) {
                    mark[static_cast<std::size_t>(s)] = stamp;
                    stack.push_back(s);
                }
            while (!stack.empty()) {
                const int s = stack.back();
                stack.pop_back();
                const NfaState& st = states[static_cast<std::size_t>(s)];
                auto push = [&](int t) {
                    if (t >= 0 && mark[static_cast<std::size_t>(t)] != stamp) {
                        mark[static_cast<std::size_t>(t)] = stamp;
                        stack.push_back(t);
                    }
                };
                if (st.op == NfaState::Op::Split) {
                    push(st.out1);
                    push(st.out2);
                } else if (st.op == NfaState::Op::StartAnchor) {
                    if (pos == 0) push(st.out1);
                } else if (st.op == NfaState::Op::EndAnchor) {
                    if (pos == text.size()) push(st.out1);
                } else if (st.op == NfaState::Op::WordBoundary) {
                    if (at_boundary) push(st.out1);
                } else if (st.op == NfaState::Op::NotWordBoundary) {
                    if (!at_boundary) push(st.out1);
                } else {
                    out.push_back(s);
                }
            }
        };

        add_closure({start}, 0, cur);
        for (std::size_t pos = 0; pos < text.size() && !cur.empty(); ++pos) {
            const auto ch = static_cast<unsigned char>(text[pos]);
            std::vector<int> step_seeds;
            for (int s : cur) {
                const NfaState& st = states[static_cast<std::size_t>(s)];
                if (st.op == NfaState::Op::Any || (st.op == NfaState::Op::Class && st.cls.test(ch)))
                    if (st.out1 >= 0) step_seeds.push_back(st.out1);
            }
            add_closure(step_seeds, pos + 1, next);
            cur.swap(next);
        }
        return std::find(cur.begin(), cur.end(), match_state) != cur.end();
    }
};

class RegexParser {
public:
    RegexParser(const std::string& pat, bool case_sensitive, ThompsonNfa& nfa, std::string& err)
        : pat_(pat), cs_(case_sensitive), nfa_(nfa), err_(err) {}

    bool compile() {
        NfaFrag root = parse_alt(0);
        if (!err_.empty()) return false;
        if (pos_ != pat_.size()) {
            err_ = "unexpected ')' in regex";
            return false;
        }
        NfaState acc;
        acc.op = NfaState::Op::Match;
        const int mid = nfa_.add_state(acc, err_);
        if (mid < 0) return false;
        if (root.start < 0) {
            nfa_.start = mid;
        } else {
            nfa_.patch(root.dangling, mid);
            nfa_.start = root.start;
        }
        nfa_.match_state = mid;
        return true;
    }

private:
    NfaFrag make_empty() {
        NfaState s;
        s.op = NfaState::Op::Split;
        const int id = nfa_.add_state(s, err_);
        if (id < 0) return {};
        return {id, {{id, 1}}};
    }

    NfaFrag concat(NfaFrag a, NfaFrag b) {
        if (a.start < 0) return b;
        if (b.start < 0) return a;
        nfa_.patch(a.dangling, b.start);
        a.dangling = std::move(b.dangling);
        return a;
    }

    NfaFrag alternate(NfaFrag a, NfaFrag b) {
        if (a.start < 0) a = make_empty();
        if (b.start < 0) b = make_empty();
        if (!err_.empty()) return {};
        NfaState s;
        s.op = NfaState::Op::Split;
        s.out1 = a.start;
        s.out2 = b.start;
        const int id = nfa_.add_state(s, err_);
        if (id < 0) return {};
        NfaFrag out;
        out.start = id;
        out.dangling = std::move(a.dangling);
        out.dangling.insert(out.dangling.end(), b.dangling.begin(), b.dangling.end());
        return out;
    }

    NfaFrag parse_alt(int depth) {
        if (depth > kMaxRegexDepth) {
            err_ = "regex group nesting exceeds maximum depth";
            return {};
        }
        NfaFrag left = parse_concat(depth);
        if (!err_.empty()) return {};
        while (pos_ < pat_.size() && pat_[pos_] == '|') {
            ++pos_;
            NfaFrag right = parse_concat(depth);
            if (!err_.empty()) return {};
            left = alternate(std::move(left), std::move(right));
            if (!err_.empty()) return {};
        }
        return left;
    }

    NfaFrag parse_concat(int depth) {
        NfaFrag acc;
        while (pos_ < pat_.size() && pat_[pos_] != ')' && pat_[pos_] != '|') {
            NfaFrag item = parse_quant(depth);
            if (!err_.empty()) return {};
            acc = concat(std::move(acc), std::move(item));
        }
        return acc;
    }

    bool parse_repeat_bounds(int& lo, int& hi) {
        // pos_ is at '{'
        const std::size_t save = pos_;
        ++pos_;
        auto read_num = [&](int& out) {
            if (pos_ >= pat_.size() || !std::isdigit(static_cast<unsigned char>(pat_[pos_]))) return false;
            int val = 0;
            while (pos_ < pat_.size() && std::isdigit(static_cast<unsigned char>(pat_[pos_]))) {
                val = val * 10 + (pat_[pos_] - '0');
                if (val > kMaxRegexRepeat) {
                    err_ = "regex repetition count exceeds safe limit";
                    return false;
                }
                ++pos_;
            }
            out = val;
            return true;
        };
        if (!read_num(lo)) {
            if (err_.empty()) {
                pos_ = save;
                return false;
            }
            return false;
        }
        hi = lo;
        if (pos_ < pat_.size() && pat_[pos_] == ',') {
            ++pos_;
            if (pos_ < pat_.size() && pat_[pos_] == '}') {
                hi = -1;  // unbounded upper
            } else if (!read_num(hi)) {
                if (err_.empty()) err_ = "invalid repetition bounds in regex";
                return false;
            }
        }
        if (pos_ >= pat_.size() || pat_[pos_] != '}') {
            err_ = "unterminated repetition brace in regex";
            return false;
        }
        ++pos_;
        if (hi >= 0 && hi < lo) {
            err_ = "invalid repetition range in regex (max < min)";
            return false;
        }
        return true;
    }

    NfaFrag parse_quant(int depth) {
        const std::size_t atom_start = pos_;
        NfaFrag atom = parse_atom(depth);
        if (!err_.empty()) return {};

        while (pos_ < pat_.size()) {
            const char q = pat_[pos_];
            if (q == '*' || q == '+' || q == '?') {
                ++pos_;
                if (pos_ < pat_.size() && pat_[pos_] == '?') ++pos_;  // non-greedy suffix (same full-match language)
                NfaState sp;
                sp.op = NfaState::Op::Split;
                if (q == '*') {
                    sp.out1 = atom.start;
                    const int id = nfa_.add_state(sp, err_);
                    if (id < 0) return {};
                    nfa_.patch(atom.dangling, id);
                    atom = {id, {{id, 2}}};
                } else if (q == '+') {
                    sp.out1 = atom.start;
                    const int id = nfa_.add_state(sp, err_);
                    if (id < 0) return {};
                    nfa_.patch(atom.dangling, id);
                    atom.dangling = {{id, 2}};
                } else {
                    sp.out1 = atom.start;
                    const int id = nfa_.add_state(sp, err_);
                    if (id < 0) return {};
                    atom.start = id;
                    atom.dangling.push_back({id, 2});
                }
            } else if (q == '{') {
                int lo = 0, hi = 0;
                if (!parse_repeat_bounds(lo, hi)) {
                    if (!err_.empty()) return {};
                    break;
                }
                if (pos_ < pat_.size() && pat_[pos_] == '?') ++pos_;
                const std::size_t after_quant = pos_;
                auto reparse_atom = [&]() -> NfaFrag {
                    const std::size_t saved = pos_;
                    pos_ = atom_start;
                    NfaFrag copy = parse_atom(depth);
                    pos_ = saved;
                    return copy;
                };
                NfaFrag built;
                if (lo == 0 && hi == 0) {
                    built = make_empty();
                } else {
                    for (int k = 0; k < lo; ++k) {
                        NfaFrag piece = (k == 0) ? std::move(atom) : reparse_atom();
                        if (!err_.empty()) return {};
                        built = concat(std::move(built), std::move(piece));
                    }
                    if (hi < 0) {
                        NfaFrag tail = (lo == 0) ? std::move(atom) : reparse_atom();
                        if (!err_.empty()) return {};
                        NfaState sp;
                        sp.op = NfaState::Op::Split;
                        sp.out1 = tail.start;
                        const int id = nfa_.add_state(sp, err_);
                        if (id < 0) return {};
                        nfa_.patch(tail.dangling, id);
                        built = concat(std::move(built), NfaFrag{id, {{id, 2}}});
                    } else {
                        for (int k = lo; k < hi; ++k) {
                            NfaFrag opt_piece = (lo == 0 && k == 0) ? std::move(atom) : reparse_atom();
                            if (!err_.empty()) return {};
                            NfaState sp;
                            sp.op = NfaState::Op::Split;
                            sp.out1 = opt_piece.start;
                            const int id = nfa_.add_state(sp, err_);
                            if (id < 0) return {};
                            opt_piece.start = id;
                            opt_piece.dangling.push_back({id, 2});
                            built = concat(std::move(built), std::move(opt_piece));
                        }
                    }
                }
                pos_ = after_quant;
                atom = std::move(built);
            } else {
                break;
            }
        }
        return atom;
    }

    // A range bound must supply one byte. Class shorthands can stand alone only.
    unsigned char class_byte() {
        const char ch = pat_[pos_++];
        if (ch != '\\') return static_cast<unsigned char>(ch);
        if (pos_ == pat_.size()) {
            err_ = "trailing backslash in regex character class";
            return 0;
        }
        const char esc = pat_[pos_++];
        if (esc == 'n') return '\n';
        if (esc == 'r') return '\r';
        if (esc == 't') return '\t';
        if (std::isalnum(static_cast<unsigned char>(esc)))
            err_ = std::string("unsupported escape '\\") + esc + "' in regex character class";
        return static_cast<unsigned char>(esc);
    }

    NfaFrag parse_char_class() {
        // pos_ is at '['
        ++pos_;
        bool neg = false;
        if (pos_ < pat_.size() && pat_[pos_] == '^') {
            neg = true;
            ++pos_;
        }
        CharBitmap bm;
        bool first = true;
        bool closed = false;
        while (pos_ < pat_.size()) {
            const char ch = pat_[pos_];
            if (ch == ']' && !first) {
                ++pos_;
                closed = true;
                break;
            }
            first = false;
            auto range_follows = [&] {
                return pos_ + 1 < pat_.size() && pat_[pos_] == '-' && pat_[pos_ + 1] != ']';
            };
            if (ch == '\\' && pos_ + 1 < pat_.size() &&
                std::string_view("dDwWsS").find(pat_[pos_ + 1]) != std::string_view::npos) {
                bm.set_escape_class(pat_[pos_ + 1]);
                pos_ += 2;
                if (range_follows()) {
                    err_ = "invalid character class range in regex";
                    return {};
                }
                continue;
            }
            const unsigned char lo_ch = class_byte();
            if (!err_.empty()) return {};
            if (range_follows()) {
                ++pos_;
                const unsigned char hi_ch = class_byte();
                if (!err_.empty()) return {};
                if (hi_ch < lo_ch) {
                    err_ = "invalid character class range in regex";
                    return {};
                }
                bm.set_range(lo_ch, hi_ch, cs_);
            } else {
                bm.set_char(lo_ch, cs_);
            }
        }
        if (!closed) {
            err_ = "unterminated character class in regex";
            return {};
        }
        if (neg) bm.invert();
        NfaState s;
        s.op = NfaState::Op::Class;
        s.cls = bm;
        const int id = nfa_.add_state(s, err_);
        if (id < 0) return {};
        return {id, {{id, 1}}};
    }

    NfaFrag parse_atom(int depth) {
        if (pos_ >= pat_.size()) {
            err_ = "unexpected end of regex";
            return {};
        }
        const char ch = pat_[pos_];
        if (ch == '*' || ch == '+' || ch == '?') {
            err_ = "quantifier has nothing to repeat in regex";
            return {};
        }
        if (ch == '(') {
            ++pos_;
            if (pos_ + 1 < pat_.size() && pat_[pos_] == '?' && pat_[pos_ + 1] == ':') {
                pos_ += 2;
            } else if (pos_ < pat_.size() && pat_[pos_] == '?') {
                err_ = "unsupported group extension in regex";
                return {};
            }
            NfaFrag inner = parse_alt(depth + 1);
            if (!err_.empty()) return {};
            if (pos_ >= pat_.size() || pat_[pos_] != ')') {
                err_ = "unterminated group in regex";
                return {};
            }
            ++pos_;
            if (inner.start < 0) return make_empty();
            return inner;
        }
        if (ch == '[') return parse_char_class();
        if (ch == '.') {
            ++pos_;
            NfaState s;
            s.op = NfaState::Op::Any;
            const int id = nfa_.add_state(s, err_);
            if (id < 0) return {};
            return {id, {{id, 1}}};
        }
        if (ch == '^') {
            ++pos_;
            NfaState s;
            s.op = NfaState::Op::StartAnchor;
            const int id = nfa_.add_state(s, err_);
            if (id < 0) return {};
            return {id, {{id, 1}}};
        }
        if (ch == '$') {
            ++pos_;
            NfaState s;
            s.op = NfaState::Op::EndAnchor;
            const int id = nfa_.add_state(s, err_);
            if (id < 0) return {};
            return {id, {{id, 1}}};
        }
        if (ch == '\\') {
            ++pos_;
            if (pos_ >= pat_.size()) {
                err_ = "trailing backslash in regex";
                return {};
            }
            const char esc = pat_[pos_++];
            if (esc >= '1' && esc <= '9') {
                err_ = "backreferences are not supported in safe regex";
                return {};
            }
            if (esc == 'b' || esc == 'B') {
                NfaState s;
                s.op = (esc == 'b') ? NfaState::Op::WordBoundary : NfaState::Op::NotWordBoundary;
                const int id = nfa_.add_state(s, err_);
                if (id < 0) return {};
                return {id, {{id, 1}}};
            }
            NfaState s;
            s.op = NfaState::Op::Class;
            if (esc == 'd' || esc == 'D' || esc == 'w' || esc == 'W' || esc == 's' || esc == 'S') {
                s.cls.set_escape_class(esc);
            } else if (esc == 't') {
                s.cls.set_char('\t', true);
            } else if (esc == 'n') {
                s.cls.set_char('\n', true);
            } else if (esc == 'r') {
                s.cls.set_char('\r', true);
            } else if (std::isalpha(static_cast<unsigned char>(esc))) {
                err_ = std::string("unsupported escape '\\") + esc + "' in safe regex";
                return {};
            } else {
                s.cls.set_char(static_cast<unsigned char>(esc), cs_);
            }
            const int id = nfa_.add_state(s, err_);
            if (id < 0) return {};
            return {id, {{id, 1}}};
        }
        ++pos_;
        NfaState s;
        s.op = NfaState::Op::Class;
        s.cls.set_char(static_cast<unsigned char>(ch), cs_);
        const int id = nfa_.add_state(s, err_);
        if (id < 0) return {};
        return {id, {{id, 1}}};
    }

    const std::string& pat_;
    bool cs_ = false;
    ThompsonNfa& nfa_;
    std::string& err_;
    std::size_t pos_ = 0;
};

}  // namespace

ExistingNormalizeStats split_existing_t_joints(Board& b, double tol_um,
                                               const std::vector<uint8_t>& editable_wires) {
    ExistingNormalizeStats stats;
    if (!(tol_um >= 0.0) || !std::isfinite(tol_um)) return stats;
    const double endpoint_eps = std::max(tol_um, 1e-3);

    struct CandPt {
        Vec2 p;
        int wire = -1;
        int pt_idx = -1;
    };
    std::map<std::pair<int, int>, std::vector<CandPt>> cands;
    for (std::size_t wi = 0; wi < b.fixed_wires.size(); ++wi) {
        const FixedWire& w = b.fixed_wires[wi];
        if (w.net < 0 || w.pts.size() < 2) continue;
        auto& list = cands[{w.net, w.layer}];
        for (std::size_t j = 0; j < w.pts.size(); ++j)
            if (finite_pt(w.pts[j])) list.push_back({w.pts[j], static_cast<int>(wi), static_cast<int>(j)});
    }
    for (const FixedVia& v : b.fixed_vias) {
        if (v.net < 0 || !finite_pt(v.pos)) continue;
        if (!valid_via_padstack(b, v) && v.layer_from < 0 && v.layer_to < 0) continue;
        const LayerSpan sp = effective_via_span(b, v);
        if (!sp.valid(static_cast<int>(b.layers.size()))) continue;
        for (int l = sp.from; l <= sp.to; ++l) cands[{v.net, l}].push_back({v.pos, -1, -1});
    }

    // Spatially index each (net, layer) candidate list so T-joint lookup scales near-linearly on
    // large boards while sorting `ts` preserves identical deterministic split order.
    std::map<std::pair<int, int>, SpatialIndex> cand_idx;
    for (const auto& [key, list] : cands) {
        std::vector<Box> boxes;
        boxes.reserve(list.size());
        for (const CandPt& cp : list) boxes.push_back({cp.p.x, cp.p.y, cp.p.x, cp.p.y});
        cand_idx[key].build(boxes, 2000.0);
    }

    for (std::size_t wi = 0; wi < b.fixed_wires.size(); ++wi) {
        FixedWire& w = b.fixed_wires[wi];
        if (w.net < 0 || w.pts.size() < 2) continue;
        if (!editable(w, wi, editable_wires)) continue;
        const auto it = cands.find({w.net, w.layer});
        if (it == cands.end() || it->second.empty()) continue;
        const auto& list = it->second;
        const SpatialIndex& sidx = cand_idx[{w.net, w.layer}];

        std::vector<Vec2> rebuilt;
        rebuilt.reserve(w.pts.size());
        rebuilt.push_back(w.pts[0]);
        bool changed = false;

        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            const Vec2 a = w.pts[k];
            const Vec2 c = w.pts[k + 1];
            if (!finite_pt(a) || !finite_pt(c)) {
                rebuilt.push_back(c);
                continue;
            }
            const Vec2 ac = c - a;
            const double len = norm(ac);
            const double len2 = dot(ac, ac);
            if (!std::isfinite(len) || !std::isfinite(len2) || len <= 2.0 * endpoint_eps || len2 <= 0.0) {
                rebuilt.push_back(c);
                continue;
            }
            Box seg_box;
            seg_box.add(a);
            seg_box.add(c);
            seg_box = seg_box.inflated(tol_um);

            std::vector<double> ts;
            sidx.query(seg_box, [&](int ci) {
                const CandPt& cp = list[static_cast<std::size_t>(ci)];
                if (cp.wire == static_cast<int>(wi) &&
                    (cp.pt_idx == static_cast<int>(k) || cp.pt_idx == static_cast<int>(k + 1)))
                    return;
                const double t = dot(cp.p - a, ac) / len2;
                if (t * len <= endpoint_eps || (1.0 - t) * len <= endpoint_eps) return;
                const Vec2 proj = a + ac * t;
                if (norm(cp.p - proj) <= tol_um) ts.push_back(t);
            });
            if (!ts.empty()) {
                std::sort(ts.begin(), ts.end());
                double last_t = 0.0;
                for (double t : ts) {
                    if ((t - last_t) * len <= endpoint_eps || (1.0 - t) * len <= endpoint_eps) continue;
                    rebuilt.push_back(a + ac * t);
                    last_t = t;
                    changed = true;
                    ++stats.t_joints_split;
                    ++stats.segments_added;
                }
            }
            rebuilt.push_back(c);
        }
        if (changed) w.pts = std::move(rebuilt);
    }
    return stats;
}

ExistingNormalizeStats normalize_existing_copper(Board& b, const ExistingNormalizeOptions& opt) {
    ExistingNormalizeStats stats;
    const double snap_tol = opt.snap_tolerance_um;
    if (snap_tol > 0.0 && std::isfinite(snap_tol)) {
        // Spatially index same-net pad centers (where Pad::pos lies on compatible layer copper)
        // and fixed via centers so snapping avoids O(N^2) scans on large boards.
        std::vector<std::size_t> pad_refs;
        std::vector<Box> pad_boxes;
        pad_refs.reserve(b.pads.size());
        pad_boxes.reserve(b.pads.size());
        for (std::size_t i = 0; i < b.pads.size(); ++i) {
            if (b.pads[i].net < 0 || !finite_pt(b.pads[i].pos)) continue;
            pad_refs.push_back(i);
            const Vec2 p = b.pads[i].pos;
            pad_boxes.push_back({p.x, p.y, p.x, p.y});
        }
        SpatialIndex pad_idx;
        pad_idx.build(pad_boxes, 2000.0);

        std::vector<std::size_t> via_refs;
        std::vector<Box> via_boxes;
        via_refs.reserve(b.fixed_vias.size());
        via_boxes.reserve(b.fixed_vias.size());
        for (std::size_t i = 0; i < b.fixed_vias.size(); ++i) {
            const FixedVia& fv = b.fixed_vias[i];
            if (fv.net < 0 || !finite_pt(fv.pos)) continue;
            if (!valid_via_padstack(b, fv) && fv.layer_from < 0 && fv.layer_to < 0) continue;
            via_refs.push_back(i);
            via_boxes.push_back({fv.pos.x, fv.pos.y, fv.pos.x, fv.pos.y});
        }
        SpatialIndex via_idx;
        via_idx.build(via_boxes, 2000.0);

        // Use the same pad floors, holes, cutouts and edge geometry as the verifier.
        // Existing copper uses the board rules without the margin for new tracks.
        RouterOptions rules;
        rules.clearance_margin_um = 0;
        rules.min_clearance_um = opt.min_clearance_um;
        rules.edge_clearance_um = opt.edge_clearance_um;
        rules.hole_clearance_um = opt.hole_clearance_um;
        auto clearance = [&](int net) {
            if (net >= 0 && static_cast<std::size_t>(net) < b.nets.size() && b.nets[net].clearance > 0)
                return net_clearance(b, net, rules);
            return std::max(b.default_clearance, rules.min_clearance_um);
        };
        auto obstacles = build_static_items(b, rules);
        using Kind = StaticItem::Kind;
        // Wire endpoints can move during this pass. Read their current positions at query time.
        std::erase_if(obstacles, [](const StaticItem& o) {
            return o.kind == Kind::ViaKeepout ||
                   (o.kind == Kind::FixedCopper && o.keepout_index < 0 && !o.is_fixed_via && o.drill == 0);
        });
        for (const auto& plane : b.planes) {
            if (plane.net < 0 || plane.outline.size() < 3) continue;
            StaticItem item;
            item.kind = Kind::FixedCopper;
            item.net = plane.net;
            item.layer = plane.layer;
            item.shape = Shape::polygon(plane.outline, plane.windows);
            item.clearance = clearance(plane.net);
            obstacles.push_back(std::move(item));
        }
        std::vector<Box> obs_boxes;
        double max_clear = std::max(b.default_clearance, opt.min_clearance_um);
        for (auto& o : obstacles) {
            if ((o.kind == Kind::Pad || o.kind == Kind::FixedCopper) && o.drill == 0)
                o.clearance = std::max(o.clearance, clearance(o.net));
            obs_boxes.push_back(o.shape.bbox());
            max_clear = std::max(max_clear, o.clearance);
        }
        std::vector<std::pair<std::size_t, std::size_t>> segments;
        for (std::size_t wi = 0; wi < b.fixed_wires.size(); ++wi) {
            const FixedWire& fw = b.fixed_wires[wi];
            max_clear = std::max(max_clear, clearance(fw.net));
            for (std::size_t k = 0; k + 1 < fw.pts.size(); ++k) {
                if (!finite_pt(fw.pts[k]) || !finite_pt(fw.pts[k + 1])) continue;
                segments.emplace_back(wi, k);
                Box bb;
                bb.add(fw.pts[k]);
                bb.add(fw.pts[k + 1]);
                obs_boxes.push_back(bb.inflated(fw.width * 0.5 + snap_tol));
            }
        }
        SpatialIndex obs_idx;
        obs_idx.build(obs_boxes, 2000.0);

        auto snap_safe = [&](std::size_t wi, std::size_t pt_idx, Vec2 target) -> bool {
            constexpr double kTol = 1e-3;
            const FixedWire& w = b.fixed_wires[wi];
            const Vec2 old_pt = w.pts[pt_idx];
            if (!b.boundaries.empty() && b.inside_outline(old_pt) && !b.inside_outline(target)) return false;
            const std::size_t adj_idx = (pt_idx == 0) ? 1 : (w.pts.size() - 2);
            const Vec2 other = w.pts[adj_idx];
            if (!finite_pt(other)) return false;
            const double half_w = w.width * 0.5;
            const Shape old_seg = Shape::capsule(other, old_pt, half_w);
            const Shape new_seg = Shape::capsule(other, target, half_w);
            const double net_c = clearance(w.net);
            // The old box also matters. A move can leave a contact outside the new box.
            Box q = new_seg.bbox();
            q.add(old_seg.bbox());
            bool safe = true;
            auto preserves_gap = [&](const Shape& shape, double need) {
                // Compare centerline distances so a deeper overlap is visible even at zero gap.
                const double after = dist_segment_shape(other, target, shape);
                if (after > half_w + kZeroGap && after >= half_w + need - kTol) return true;
                return after + kZeroGap >= dist_segment_shape(other, old_pt, shape);
            };
            auto preserves_contact = [&](const Shape& shape) {
                return !shapes_connect(old_seg, shape) || shapes_connect(new_seg, shape);
            };
            obs_idx.query(q.inflated(max_clear + 1.0), [&](int oi) -> bool {
                const auto index = static_cast<std::size_t>(oi);
                if (index >= obstacles.size()) {
                    const auto [wire, k] = segments[index - obstacles.size()];
                    const FixedWire& fw = b.fixed_wires[wire];
                    if (fw.layer != w.layer || (wire == wi && k == std::min(pt_idx, adj_idx))) return true;
                    const Shape seg = Shape::capsule(fw.pts[k], fw.pts[k + 1], fw.width * 0.5);
                    safe = fw.net == w.net ? preserves_contact(seg)
                                            : preserves_gap(seg, std::max(net_c, clearance(fw.net)));
                    return safe;
                }
                const auto& o = obstacles[index];
                if (o.layer >= 0 && o.layer != w.layer) return true;
                if (o.net == w.net) {
                    if ((o.kind == Kind::Pad || o.kind == Kind::FixedCopper) && o.keepout_index < 0 &&
                        !o.pad_hole && o.drill == 0)
                        safe = preserves_contact(o.shape);
                } else {
                    const bool own_rule = o.kind == Kind::Edge || o.kind == Kind::MaskKeepout || o.rule_area;
                    // A track must clear a fixed drill by both the net and hole limits.
                    // The verifier checks a new via's own drill separately.
                    safe = preserves_gap(o.shape, own_rule ? o.clearance : std::max(net_c, o.clearance));
                }
                return safe;
            });
            return safe;
        };

        struct WireEnd {
            std::size_t wire = 0;
            std::size_t pt_idx = 0;
            int net = -1;
            int layer = 0;
            bool anchored = false;
        };
        std::vector<WireEnd> ends;
        ends.reserve(b.fixed_wires.size() * 2);
        for (std::size_t wi = 0; wi < b.fixed_wires.size(); ++wi) {
            const FixedWire& w = b.fixed_wires[wi];
            if (w.net < 0 || w.pts.size() < 2) continue;
            const bool fixed = !editable(w, wi, opt.editable_wires);
            if (finite_pt(w.pts.front())) ends.push_back({wi, 0, w.net, w.layer, fixed});
            if (finite_pt(w.pts.back())) ends.push_back({wi, w.pts.size() - 1, w.net, w.layer, fixed});
        }

        // Pass 1 (order-independent, spatially indexed): snap wire endpoints to the nearest valid
        // same-net pad origin (lying on compatible copper) or spanning via center. Endpoints
        // already exact (d == 0) on either anchor stay anchored in place for strict idempotency.
        struct AnchorCand {
            double d = 0.0;
            int kind = 0;  // 0 = pad, 1 = via
            std::size_t idx = 0;
            Vec2 pos;
        };
        std::vector<AnchorCand> acands;
        for (WireEnd& e : ends) {
            if (e.anchored) continue;
            Vec2& p = b.fixed_wires[e.wire].pts[e.pt_idx];
            const Box q = Box{p.x, p.y, p.x, p.y}.inflated(snap_tol);
            acands.clear();
            pad_idx.query(q, [&](int qi) {
                const std::size_t pi = pad_refs[static_cast<std::size_t>(qi)];
                const Pad& pad = b.pads[pi];
                if (pad.net != e.net || !pad_origin_on_layer_copper(pad, e.layer)) return;
                const double d = norm(p - pad.pos);
                if (d <= snap_tol) acands.push_back({d, 0, pi, pad.pos});
            });
            via_idx.query(q, [&](int qi) {
                const std::size_t vi = via_refs[static_cast<std::size_t>(qi)];
                const FixedVia& fv = b.fixed_vias[vi];
                if (fv.net != e.net || !via_spans(b, fv, e.layer)) return;
                const double d = norm(p - fv.pos);
                if (d <= snap_tol) acands.push_back({d, 1, vi, fv.pos});
            });
            if (acands.empty()) continue;
            std::sort(acands.begin(), acands.end(), [](const AnchorCand& a, const AnchorCand& c) {
                if (a.d != c.d) return a.d < c.d;
                if (a.kind != c.kind) return a.kind < c.kind;
                return a.idx < c.idx;
            });
            if (acands[0].d == 0.0) {
                e.anchored = true;
                continue;
            }
            for (const AnchorCand& cand : acands) {
                if (!snap_safe(e.wire, e.pt_idx, cand.pos)) continue;
                p = cand.pos;
                if (cand.kind == 0) ++stats.endpoints_snapped_to_pad;
                else ++stats.endpoints_snapped_to_via;
                e.anchored = true;
                break;
            }
        }

        // Pass 2 (spatially indexed): snap remaining unanchored wire endpoints to earlier wire
        // endpoints on the same (net, layer) with deterministic (distance, index) tie-breaking.
        std::map<std::pair<int, int>, std::vector<std::size_t>> ends_by_net_layer;
        for (std::size_t i = 0; i < ends.size(); ++i)
            ends_by_net_layer[{ends[i].net, ends[i].layer}].push_back(i);

        struct WireCand {
            double d = 0.0;
            std::size_t pos_v = 0;
            Vec2 pos;
        };
        std::vector<WireCand> wcands;
        for (const auto& [key, group] : ends_by_net_layer) {
            std::vector<Box> gboxes;
            gboxes.reserve(group.size());
            for (std::size_t ei : group) {
                const Vec2 pt = b.fixed_wires[ends[ei].wire].pts[ends[ei].pt_idx];
                gboxes.push_back({pt.x, pt.y, pt.x, pt.y});
            }
            SpatialIndex gidx;
            gidx.build(gboxes, 2000.0);

            for (std::size_t pos_u = 0; pos_u < group.size(); ++pos_u) {
                WireEnd& u = ends[group[pos_u]];
                if (u.anchored) continue;
                Vec2& pu = b.fixed_wires[u.wire].pts[u.pt_idx];
                // Earlier endpoints moved by at most snap_tol, so querying 2 * snap_tol around pu
                // against initial positions is guaranteed to cover every earlier endpoint within snap_tol.
                const Box q = Box{pu.x, pu.y, pu.x, pu.y}.inflated(2.0 * snap_tol + 1.0);
                wcands.clear();
                gidx.query(q, [&](int qi) {
                    const auto pos_v = static_cast<std::size_t>(qi);
                    const WireEnd& v = ends[group[pos_v]];
                    // A fixed target cannot move, even if it follows this wire in the file.
                    if (pos_v >= pos_u && !v.anchored) return;
                    if (v.wire == u.wire) return;
                    const Vec2 pv = b.fixed_wires[v.wire].pts[v.pt_idx];
                    const double d = norm(pu - pv);
                    if (d <= snap_tol) wcands.push_back({d, pos_v, pv});
                });
                if (wcands.empty()) continue;
                std::sort(wcands.begin(), wcands.end(), [](const WireCand& a, const WireCand& c) {
                    if (a.d != c.d) return a.d < c.d;
                    return a.pos_v < c.pos_v;
                });
                if (wcands[0].d == 0.0) continue;
                for (const WireCand& cand : wcands) {
                    if (!snap_safe(u.wire, u.pt_idx, cand.pos)) continue;
                    pu = cand.pos;
                    ++stats.endpoints_snapped_to_wire;
                    break;
                }
            }
        }
    }

    if (opt.split_t_joints) {
        const ExistingNormalizeStats split = split_existing_t_joints(b, opt.t_joint_tolerance_um, opt.editable_wires);
        stats.t_joints_split = split.t_joints_split;
        stats.segments_added = split.segments_added;
    }
    return stats;
}

bool NetScopeFilter::pattern_matches(const std::string& pattern, const std::string& net_name, bool case_sensitive,
                                     std::string* error) {
    if (error) error->clear();
    std::string body;
    if (is_regex_pattern(pattern, body)) {
        if (body.size() > kMaxRegexLen) {
            if (error) *error = "regex pattern exceeds maximum safe length";
            return false;
        }
        ThompsonNfa nfa;
        std::string err;
        RegexParser parser(body, case_sensitive, nfa, err);
        if (!parser.compile()) {
            if (error) *error = err;
            return false;
        }
        return nfa.full_match(net_name);
    }
    return glob_match(pattern, net_name, case_sensitive);
}

std::vector<std::string> NetScopeFilter::validate() const {
    std::vector<std::string> errors;
    auto check_list = [&](const std::vector<std::string>& pats, bool strip_bang, const char* label) {
        for (const std::string& raw : pats) {
            const std::string pat = (strip_bang && !raw.empty() && raw[0] == '!') ? raw.substr(1) : raw;
            std::string err;
            pattern_matches(pat, "", case_sensitive, &err);
            if (!err.empty()) errors.push_back(std::string(label) + " '" + raw + "': " + err);
        }
    };
    check_list(include_patterns, true, "include pattern");
    check_list(exclude_patterns, true, "exclude pattern");
    check_list(protected_nets, false, "protected net pattern");
    return errors;
}

bool NetScopeFilter::net_included(const std::string& net_name) const {
    bool has_positive = false;
    bool matched_positive = false;
    bool inline_excluded = false;
    std::string err;
    for (const std::string& raw : include_patterns) {
        if (!raw.empty() && raw[0] == '!') {
            const bool hit = pattern_matches(raw.substr(1), net_name, case_sensitive, &err);
            if (!err.empty() || hit) inline_excluded = true;
        } else {
            has_positive = true;
            const bool hit = pattern_matches(raw, net_name, case_sensitive, &err);
            if (!err.empty()) return false;
            if (hit) matched_positive = true;
        }
    }
    if (has_positive && !matched_positive) return false;
    if (inline_excluded) return false;
    for (const std::string& raw : exclude_patterns) {
        const std::string pat = (!raw.empty() && raw[0] == '!') ? raw.substr(1) : raw;
        const bool hit = pattern_matches(pat, net_name, case_sensitive, &err);
        if (!err.empty() || hit) return false;
    }
    return true;
}

bool NetScopeFilter::net_protected(const std::string& net_name) const {
    std::string err;
    for (const std::string& pat : protected_nets) {
        const bool hit = pattern_matches(pat, net_name, case_sensitive, &err);
        if (!err.empty() || hit) return true;
    }
    return false;
}

bool NetScopeFilter::net_routable(const std::string& net_name) const {
    if (!validate().empty()) return false;
    return net_included(net_name) && !net_protected(net_name);
}

bool NetScopeFilter::copper_id_locked(const std::string& id) const {
    if (id.empty()) return false;
    return locked_copper_ids.contains(id);
}

bool NetScopeFilter::wire_locked(std::size_t wire_index) const {
    return wire_index < fixed_wire_ids.size() && copper_id_locked(fixed_wire_ids[wire_index]);
}

bool NetScopeFilter::via_locked(std::size_t via_index) const {
    return via_index < fixed_via_ids.size() && copper_id_locked(fixed_via_ids[via_index]);
}

std::vector<uint8_t> NetScopeFilter::included_mask(const Board& b) const {
    std::vector<uint8_t> mask(b.nets.size(), 0);
    if (!validate().empty()) return mask;
    for (std::size_t i = 0; i < b.nets.size(); ++i) mask[i] = net_included(b.nets[i].name) ? 1 : 0;
    return mask;
}

std::vector<uint8_t> NetScopeFilter::protected_mask(const Board& b) const {
    std::vector<uint8_t> mask(b.nets.size(), 0);
    if (!validate().empty()) {
        mask.assign(b.nets.size(), 1);
        return mask;
    }
    for (std::size_t i = 0; i < b.nets.size(); ++i) mask[i] = net_protected(b.nets[i].name) ? 1 : 0;
    return mask;
}

std::vector<uint8_t> NetScopeFilter::routable_mask(const Board& b) const {
    std::vector<uint8_t> mask(b.nets.size(), 0);
    if (!validate().empty()) return mask;
    for (std::size_t i = 0; i < b.nets.size(); ++i)
        mask[i] = net_included(b.nets[i].name) && !net_protected(b.nets[i].name);
    return mask;
}

std::vector<uint8_t> NetScopeFilter::editable_wires(const Board& b, const RouterOptions& opt) const {
    auto nets = routable_mask(b);
    // The CLI uses exact names for selection. A reroute request also selects the net.
    const bool select = !opt.only_nets.empty() || !opt.only_parts.empty();
    std::set<std::string> names(opt.only_nets.begin(), opt.only_nets.end());
    names.insert(opt.reroute_nets.begin(), opt.reroute_nets.end());
    const std::set<std::string> parts(opt.only_parts.begin(), opt.only_parts.end());
    const std::set<std::string> protected_names(opt.protected_nets.begin(), opt.protected_nets.end());
    for (std::size_t i = 0; i < nets.size(); ++i) {
        const Net& net = b.nets[i];
        const bool excluded = select && !names.contains(net.name) &&
            std::none_of(net.pads.begin(), net.pads.end(), [&](int pi) { return parts.contains(b.pads[pi].ref); });
        if (excluded || protected_names.contains(net.name)) nets[i] = 0;
    }
    std::vector<uint8_t> mask(b.fixed_wires.size());
    for (std::size_t i = 0; i < mask.size(); ++i) {
        const auto& w = b.fixed_wires[i];
        mask[i] = w.net >= 0 && static_cast<std::size_t>(w.net) < nets.size() && nets[w.net] &&
                  !w.locked && !wire_locked(i);
    }
    return mask;
}

ExistingCopper analyse_existing(const Board& b, const std::vector<uint8_t>& reroute, const std::vector<uint8_t>& prune) {
    static const NetScopeFilter kDefaultScope;
    return analyse_existing(b, reroute, prune, kDefaultScope);
}

ExistingCopper analyse_existing(const Board& b, const std::vector<uint8_t>& reroute, const std::vector<uint8_t>& prune,
                                const NetScopeFilter& scope, const Box* region) {
    ExistingCopper ec;
    // A wire of fewer than two points has no pieces: the session can't write it (write_ses
    // leaves it out), so it can't count as connecting anything.
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const FixedWire& w = b.fixed_wires[i];
        for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
            ExistingSeg s;
            s.wire = static_cast<int>(i);
            s.k = static_cast<int>(k);
            s.net = w.net;
            s.layer = w.layer;
            s.a = w.pts[k];
            s.b = w.pts[k + 1];
            s.width = w.width;
            ec.segs.push_back(s);
        }
    }
    const std::size_t P = b.pads.size(), S = ec.segs.size(), V = b.fixed_vias.size();
    ec.seg_removed.assign(S, Removal::Kept);
    ec.via_removed.assign(V, Removal::Kept);

    // Fail closed: if any scope pattern fails validation, treat every net as immutable so a
    // malformed protection or exclusion regex can never accidentally reroute or prune copper.
    const std::vector<uint8_t> net_mutable = scope.routable_mask(b);
    std::vector<uint8_t> wire_is_locked(b.fixed_wires.size(), 0);
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) wire_is_locked[i] = scope.wire_locked(i) ? 1 : 0;
    std::vector<uint8_t> via_is_locked(V, 0);
    for (std::size_t v = 0; v < V; ++v) via_is_locked[v] = scope.via_locked(v) ? 1 : 0;

    auto mutable_net = [&](int net) {
        return net >= 0 && static_cast<std::size_t>(net) < net_mutable.size() && net_mutable[static_cast<std::size_t>(net)];
    };
    auto flagged = [](const std::vector<uint8_t>& f, int net) {
        return net >= 0 && static_cast<std::size_t>(net) < f.size() && f[static_cast<std::size_t>(net)];
    };
    auto inside = [region](Vec2 pt) {
        // A DSN coordinate converted to micrometres can round just inside an
        // equal box limit. Allow for parsing and scaling at this magnitude.
        auto before = [](double a, double b) {
            const double scale = std::max(std::abs(a), std::abs(b));
            return b - a > 2 * std::numeric_limits<double>::epsilon() * scale;
        };
        return before(region->x0, pt.x) && before(pt.x, region->x1) &&
               before(region->y0, pt.y) && before(pt.y, region->y1);
    };
    for (std::size_t s = 0; s < S; ++s) {
        const auto& seg = ec.segs[s];
        const auto wire = static_cast<std::size_t>(seg.wire);
        if (region && (b.fixed_wires[wire].locked || !inside(seg.a) || !inside(seg.b))) continue;
        if (flagged(reroute, seg.net) && mutable_net(seg.net) && !wire_is_locked[wire])
            ec.seg_removed[s] = Removal::Rerouted;
    }
    for (std::size_t v = 0; v < V; ++v) {
        const int net = b.fixed_vias[v].net;
        if (region && (b.fixed_vias[v].locked || !inside(b.fixed_vias[v].pos))) continue;
        if (flagged(reroute, net) && mutable_net(net) && !via_is_locked[v]) ec.via_removed[v] = Removal::Rerouted;
    }

    // Elements: pads [0, P), pieces [P, P + S), vias [P + S, P + S + V). Touches are only
    // between elements of the same net; bounding boxes (copper extent plus the tolerance)
    // filter the exact tests.
    const std::size_t E = P + S + V;
    std::vector<int> net_of(E, -1);
    std::vector<Box> box(E);
    for (std::size_t i = 0; i < P; ++i) {
        net_of[i] = b.pads[i].net;
        for (const auto& c : b.pads[i].copper) box[i].add(c.shape.bbox());
    }
    for (std::size_t s = 0; s < S; ++s) {
        const ExistingSeg& g = ec.segs[s];
        net_of[P + s] = g.net;
        box[P + s].add(g.a);
        box[P + s].add(g.b);
        box[P + s] = box[P + s].inflated(g.width / 2);
    }
    for (std::size_t v = 0; v < V; ++v) {
        const FixedVia& fv = b.fixed_vias[v];
        net_of[P + S + v] = fv.net;
        box[P + S + v].add(fv.pos);
        box[P + S + v] = box[P + S + v].inflated(via_r(b, fv));
    }
    auto touches = [&](std::size_t i, std::size_t j) {
        if (i > j) std::swap(i, j);
        const Box bi = box[i].inflated(kTouchTol);
        const Box& bj = box[j];
        if (bi.empty() || bj.empty() || bi.x1 < bj.x0 || bj.x1 < bi.x0 || bi.y1 < bj.y0 || bj.y1 < bi.y0) return false;
        if (j < P) return touch_pad_pad(b.pads[i], b.pads[j]);
        if (i < P && j < P + S) return touch_seg_pad(ec.segs[j - P], b.pads[i]);
        if (i < P) return touch_via_pad(b, b.fixed_vias[j - P - S], b.pads[i]);
        if (j < P + S) return touch_seg_seg(ec.segs[i - P], ec.segs[j - P]);
        if (i < P + S) return touch_seg_via(b, ec.segs[i - P], b.fixed_vias[j - P - S]);
        return touch_via_via(b, b.fixed_vias[i - P - S], b.fixed_vias[j - P - S]);
    };
    auto removed = [&](std::size_t e) {
        if (e < P) return false;
        if (e < P + S) return ec.seg_removed[e - P] != Removal::Kept;
        return ec.via_removed[e - P - S] != Removal::Kept;
    };
    auto locked_elem = [&](std::size_t e) {
        if (e < P) return true;
        if (e < P + S) return wire_is_locked[static_cast<std::size_t>(ec.segs[e - P].wire)] != 0;
        return via_is_locked[e - P - S] != 0;
    };
    auto remove = [&](std::size_t e, Removal why) {
        if (e < P + S) ec.seg_removed[e - P] = why;
        else ec.via_removed[e - P - S] = why;
    };

    // Same-net element lists, and every touching pair among the kept ones.
    std::map<int, std::vector<std::size_t>> by_net;
    for (std::size_t e = 0; e < E; ++e)
        if (net_of[e] >= 0 && !removed(e)) by_net[net_of[e]].push_back(e);
    std::vector<std::vector<std::size_t>> adj(E);
    for (const auto& [net, els] : by_net) {
        // The chords of the arcs can give a net many thousand pieces, so compare only near ones.
        std::vector<Box> boxes;
        Box area;
        for (const std::size_t e : els) {
            boxes.push_back(box[e]);
            area.add(box[e]);
        }
        // On average, a bucket has not more than one element, and the table has approximately one bucket for each.
        const double w = area.x1 - area.x0, h = area.y1 - area.y0, n = static_cast<double>(els.size());
        SpatialIndex index;
        index.build(boxes, std::max(std::sqrt(w * h / n), (w + h) / n));
        for (std::size_t x = 0; x < els.size(); ++x)
            index.query(boxes[x].inflated(kTouchTol), [&](int y) {
                const std::size_t other = els[static_cast<std::size_t>(y)];
                if (other > els[x] && touches(els[x], other)) {
                    adj[els[x]].push_back(other);
                    adj[other].push_back(els[x]);
                }
            });
        for (const std::size_t e : els) std::sort(adj[e].begin(), adj[e].end());
    }
    // Pours the copper reaches: they connect it as a pad would (a via into a ground plane,
    // or a trace that crosses a same-net pour even when neither endpoint lies inside it).
    struct PlaneRegion {
        int net = -1;
        int layer = -1;
        Shape shape;
        Box bb;
    };
    std::vector<PlaneRegion> plane_regions;
    plane_regions.reserve(b.planes.size());
    for (const auto& pl : b.planes) {
        if (pl.net < 0 || pl.outline.size() < 3) continue;
        Shape sh = Shape::polygon(pl.outline);
        sh.holes.reserve(pl.windows.size());
        for (const auto& w : pl.windows) {
            if (w.size() >= 3) sh.holes.push_back(Shape::polygon(w));
        }
        const Box bb = sh.bbox();
        if (!bb.empty()) plane_regions.push_back({pl.net, pl.layer, std::move(sh), bb});
    }

    std::vector<int> pours(E, 0);
    if (!plane_regions.empty()) {
        for (std::size_t s = 0; s < S; ++s) {
            const ExistingSeg& g = ec.segs[s];
            if (g.net < 0 || !finite_pt(g.a) || !finite_pt(g.b)) continue;
            const Shape seg = Shape::capsule(g.a, g.b, std::max(0.0, g.width) * 0.5);
            const Box sbb = seg.bbox().inflated(kZeroGap);
            int count = 0;
            for (const PlaneRegion& pr : plane_regions) {
                if (pr.net != g.net || pr.layer != g.layer) continue;
                if (sbb.x1 < pr.bb.x0 || pr.bb.x1 < sbb.x0 || sbb.y1 < pr.bb.y0 || pr.bb.y1 < sbb.y0) continue;
                if (shapes_connect(seg, pr.shape)) ++count;
            }
            pours[P + s] = count;
        }
        for (std::size_t v = 0; v < V; ++v) {
            const FixedVia& fv = b.fixed_vias[v];
            if (fv.net < 0 || !finite_pt(fv.pos)) continue;
            const double vr = via_r(b, fv);
            const Shape via = Shape::circle(fv.pos, vr);
            for (const PlaneRegion& pr : plane_regions) {
                if (pr.net != fv.net || !via_spans(b, fv, pr.layer)) continue;
                if (fv.pos.x + vr + kZeroGap < pr.bb.x0 || pr.bb.x1 < fv.pos.x - vr - kZeroGap ||
                    fv.pos.y + vr + kZeroGap < pr.bb.y0 || pr.bb.y1 < fv.pos.y - vr - kZeroGap) continue;
                if (shapes_connect(via, pr.shape)) ++pours[P + S + v];
            }
        }
    }

    // Dangling copper. A loose end is an element touching at most one other kept element (a
    // pour counts as one), or a piece of wire with a free end whose every neighbour touches its
    // other end: a stub hanging off a junction. A piece whose middle joins others is kept.
    // Removing a loose end may make its neighbour one, so this walks back to the first junction.
    auto prunable = [&](std::size_t e) {
        return e >= P && !removed(e) && !locked_elem(e) && flagged(prune, net_of[e]) && mutable_net(net_of[e]);
    };
    // Does element o connect to the end cap of piece s at point p?
    auto at_end = [&](const ExistingSeg& s, Vec2 p, std::size_t o) {
        const Shape cap = Shape::circle(p, s.width * 0.5);
        if (o < P) {
            for (const auto& c : b.pads[o].copper)
                if (pad_on_layer(c, s.layer) && shapes_connect(cap, c.shape)) return true;
            return false;
        }
        if (o < P + S) {
            const ExistingSeg& t = ec.segs[o - P];
            return t.layer == s.layer && shapes_connect(cap, Shape::capsule(t.a, t.b, t.width * 0.5));
        }
        const FixedVia& v = b.fixed_vias[o - P - S];
        return via_spans(b, v, s.layer) && shapes_connect(cap, Shape::circle(v.pos, via_r(b, v)));
    };
    auto loose = [&](std::size_t e) {
        std::vector<std::size_t> live;
        for (std::size_t o : adj[e])
            if (!removed(o)) live.push_back(o);
        if (live.size() + static_cast<std::size_t>(pours[e]) <= 1) return true;
        if (pours[e] > 0 || e >= P + S) return false;
        const ExistingSeg& s = ec.segs[e - P];
        bool stub = false;
        for (const auto& [end, other] : {std::pair{s.a, s.b}, std::pair{s.b, s.a}}) {
            bool free = true, all_other = true;
            for (std::size_t o : live) {
                free &= !at_end(s, end, o);
                all_other &= at_end(s, other, o);
            }
            stub |= free && all_other;
        }
        if (!stub) return false;
        // A stub off a junction goes only if the junction holds without it: its neighbours
        // must touch one another directly. Otherwise its end may be their only bridge (two
        // pads joined by a track's end cap), and it is kept.
        std::vector<int> part(live.size());
        for (std::size_t i = 0; i < live.size(); ++i) part[i] = static_cast<int>(i);
        auto root = [&](int i) {
            while (part[static_cast<std::size_t>(i)] != i) i = part[static_cast<std::size_t>(i)];
            return i;
        };
        for (std::size_t i = 0; i < live.size(); ++i)
            for (std::size_t j = i + 1; j < live.size(); ++j)
                if (std::find(adj[live[i]].begin(), adj[live[i]].end(), live[j]) != adj[live[i]].end())
                    part[static_cast<std::size_t>(root(static_cast<int>(j)))] = root(static_cast<int>(i));
        for (std::size_t i = 1; i < live.size(); ++i)
            if (root(static_cast<int>(i)) != root(0)) return false;
        return true;
    };
    auto peel_loose = [&]() {
        bool removed_any = false;
        std::vector<std::size_t> todo;
        std::vector<uint8_t> queued(E, 0);
        for (std::size_t e = P; e < E; ++e)
            if (prunable(e) && loose(e)) {
                todo.push_back(e);
                queued[e] = 1;
            }
        while (!todo.empty()) {
            const std::size_t e = todo.back();
            todo.pop_back();
            queued[e] = 0;
            if (!prunable(e) || !loose(e)) continue;
            remove(e, Removal::Dangling);
            removed_any = true;
            for (std::size_t o : adj[e])
                if (!queued[o] && prunable(o) && loose(o)) {
                    todo.push_back(o);
                    queued[o] = 1;
                }
        }
        return removed_any;
    };
    peel_loose();

    // Connected components of kept elements, and closed-ring / island pruning on pruned nets.
    auto build_components = [&]() {
        UnionFind uf(E);
        for (std::size_t e = 0; e < E; ++e)
            if (!removed(e))
                for (std::size_t o : adj[e])
                    if (!removed(o)) uf.unite(static_cast<int>(e), static_cast<int>(o));
        return uf;
    };
    UnionFind uf = build_components();

    // Fixed-point loop: prune unanchored islands/single-pad dead rings, peel dead leaf cycles
    // and bridge blocks via iterative Tarjan biconnected components + block-cut tree (O(V + E),
    // zero recursion), and re-run loose-end peeling until no further dangling copper remains.
    std::vector<int> elem_stamp(E, 0);
    int cur_stamp = 0;
    for (;;) {
        bool pass_removed = false;

        // Islands and single-anchor dead rings: kept copper of a pruned net whose component has
        // no pour anchor and at most one pad-or-locked-copper anchor (cannot join two anchors or
        // reach a pour) is dangling regardless of cyclic topology. Pour-anchored copper and
        // copper connecting a pad to locked copper are kept intact.
        std::vector<int> pad_count(E, 0);
        std::vector<int> pour_count(E, 0);
        std::vector<int> locked_count(E, 0);
        for (std::size_t e = 0; e < E; ++e) {
            if (removed(e)) continue;
            const auto r = static_cast<std::size_t>(uf.find(static_cast<int>(e)));
            if (e < P) ++pad_count[r];
            else {
                if (pours[e] > 0) ++pour_count[r];
                if (locked_elem(e)) ++locked_count[r];
            }
        }
        for (std::size_t e = P; e < E; ++e) {
            if (!prunable(e)) continue;
            const auto r = static_cast<std::size_t>(uf.find(static_cast<int>(e)));
            if (pour_count[r] == 0 && pad_count[r] + locked_count[r] <= 1) {
                remove(e, Removal::Dangling);
                pass_removed = true;
            }
        }

        // Closed-ring walk guard for anchored components (e.g. a dead loop, figure-8 lobe, or
        // bridge-separated dead rings attached to an otherwise valid 2-anchor or pour-anchored
        // route): decompose each component's junction-hub graph into biconnected components and
        // peel dead leaf cycles and leaf bridge blocks with exact bridge-safety verification.
        std::map<std::size_t, std::vector<std::size_t>> pruned_comps;
        for (std::size_t e = 0; e < E; ++e) {
            if (removed(e) || net_of[e] < 0) continue;
            if (!flagged(prune, net_of[e]) || !mutable_net(net_of[e])) continue;
            const auto r = static_cast<std::size_t>(uf.find(static_cast<int>(e)));
            if (pad_count[r] + locked_count[r] >= 2 || pour_count[r] > 0) pruned_comps[r].push_back(e);
        }

        for (const auto& [comp_root, comp_els] : pruned_comps) {
        (void)comp_root;
        std::size_t comp_copper = 0;
        for (std::size_t e : comp_els)
            if (e >= P) ++comp_copper;
        if (comp_copper < 2) continue;

        // Assign endpoint/via slots for kept copper in this component.
        std::vector<int> slot_a(comp_els.size(), -1), slot_b(comp_els.size(), -1);
        std::map<std::size_t, std::size_t> local_idx;
        int nslots = 0;
        for (std::size_t i = 0; i < comp_els.size(); ++i) {
            local_idx[comp_els[i]] = i;
            const std::size_t e = comp_els[i];
            if (e >= P && e < P + S) {
                slot_a[i] = nslots++;
                slot_b[i] = nslots++;
            } else if (e >= P + S) {
                slot_a[i] = nslots++;
            }
        }
        UnionFind slot_uf(static_cast<std::size_t>(nslots));
        for (std::size_t i = 0; i < comp_els.size(); ++i) {
            const std::size_t u = comp_els[i];
            if (u < P) continue;
            for (std::size_t v : adj[u]) {
                if (v <= u || v < P || removed(v)) continue;
                const auto it = local_idx.find(v);
                if (it == local_idx.end()) continue;
                const std::size_t j = it->second;
                if (u < P + S && v < P + S) {
                    const ExistingSeg& su = ec.segs[u - P];
                    const ExistingSeg& sv = ec.segs[v - P];
                    if (su.layer != sv.layer) continue;
                    const Vec2 pu[2] = {su.a, su.b};
                    const Vec2 pv[2] = {sv.a, sv.b};
                    const int su_s[2] = {slot_a[i], slot_b[i]};
                    const int sv_s[2] = {slot_a[j], slot_b[j]};
                    for (int a = 0; a < 2; ++a)
                        for (int c = 0; c < 2; ++c)
                            if (norm(pu[a] - pv[c]) <= kTouchTol) slot_uf.unite(su_s[a], sv_s[c]);
                } else if (u < P + S && v >= P + S) {
                    const ExistingSeg& su = ec.segs[u - P];
                    const FixedVia& fv = b.fixed_vias[v - P - S];
                    if (!via_spans(b, fv, su.layer)) continue;
                    if (norm(su.a - fv.pos) <= kTouchTol) slot_uf.unite(slot_a[i], slot_a[j]);
                    if (norm(su.b - fv.pos) <= kTouchTol) slot_uf.unite(slot_b[i], slot_a[j]);
                } else if (u >= P + S && v >= P + S) {
                    const FixedVia& fu = b.fixed_vias[u - P - S];
                    const FixedVia& fv = b.fixed_vias[v - P - S];
                    if (norm(fu.pos - fv.pos) <= kTouchTol) slot_uf.unite(slot_a[i], slot_a[j]);
                }
            }
        }

        // Compact vertices of the junction-hub graph H.
        std::vector<int> hub_id(static_cast<std::size_t>(nslots), -1);
        int nv = 0;
        for (int s = 0; s < nslots; ++s) {
            const int r = slot_uf.find(s);
            if (hub_id[static_cast<std::size_t>(r)] < 0) hub_id[static_cast<std::size_t>(r)] = nv++;
            hub_id[static_cast<std::size_t>(s)] = hub_id[static_cast<std::size_t>(r)];
        }
        std::vector<int> pad_vid(comp_els.size(), -1);
        for (std::size_t i = 0; i < comp_els.size(); ++i)
            if (comp_els[i] < P) pad_vid[i] = nv++;

        std::vector<uint8_t> v_anchor(static_cast<std::size_t>(nv), 0);
        for (std::size_t i = 0; i < comp_els.size(); ++i)
            if (pad_vid[i] >= 0) v_anchor[static_cast<std::size_t>(pad_vid[i])] = 1;

        struct HEdge {
            int u = -1, v = -1;
            std::size_t elem = std::numeric_limits<std::size_t>::max();
            bool locked = false;
        };
        std::vector<HEdge> hedges;
        auto add_hedge = [&](int u, int v, std::size_t elem, bool locked) {
            if (u < 0 || v < 0) return;
            if (u == v) {
                const int mid = nv++;
                v_anchor.push_back(0);
                hedges.push_back({u, mid, elem, locked});
                hedges.push_back({mid, v, elem, locked});
                return;
            }
            hedges.push_back({u, v, elem, locked});
        };

        std::vector<std::vector<std::size_t>> hub_vias(static_cast<std::size_t>(nv));
        for (std::size_t i = 0; i < comp_els.size(); ++i) {
            const std::size_t e = comp_els[i];
            if (e >= P && e < P + S) {
                const int ha = hub_id[static_cast<std::size_t>(slot_a[i])];
                const int hb = hub_id[static_cast<std::size_t>(slot_b[i])];
                if (pours[e] > 0) {
                    v_anchor[static_cast<std::size_t>(ha)] = 1;
                    v_anchor[static_cast<std::size_t>(hb)] = 1;
                }
                add_hedge(ha, hb, e, !prunable(e));
            } else if (e >= P + S) {
                const int hv = hub_id[static_cast<std::size_t>(slot_a[i])];
                if (pours[e] > 0 || !prunable(e)) v_anchor[static_cast<std::size_t>(hv)] = 1;
                hub_vias[static_cast<std::size_t>(hv)].push_back(e);
            }
        }
        // Connect pads and any non-endpoint (e.g. unsplit interior) copper touches structurally.
        for (std::size_t i = 0; i < comp_els.size(); ++i) {
            const std::size_t u = comp_els[i];
            if (u < P) {
                for (std::size_t v : adj[u]) {
                    if (v < P || removed(v)) continue;
                    const auto it = local_idx.find(v);
                    if (it == local_idx.end()) continue;
                    const std::size_t j = it->second;
                    if (v < P + S) {
                        const ExistingSeg& sv = ec.segs[v - P];
                        const bool ta = at_end(sv, sv.a, u);
                        const bool tb = at_end(sv, sv.b, u);
                        const int ha = hub_id[static_cast<std::size_t>(slot_a[j])];
                        const int hb = hub_id[static_cast<std::size_t>(slot_b[j])];
                        if (ta) add_hedge(pad_vid[i], ha, std::numeric_limits<std::size_t>::max(), false);
                        if (tb) add_hedge(pad_vid[i], hb, std::numeric_limits<std::size_t>::max(), false);
                        if (!ta && !tb) {
                            add_hedge(pad_vid[i], ha, std::numeric_limits<std::size_t>::max(), false);
                            add_hedge(pad_vid[i], hb, std::numeric_limits<std::size_t>::max(), false);
                        }
                    } else {
                        const int hv = hub_id[static_cast<std::size_t>(slot_a[j])];
                        add_hedge(pad_vid[i], hv, std::numeric_limits<std::size_t>::max(), false);
                    }
                }
            } else if (u < P + S) {
                const int hau = hub_id[static_cast<std::size_t>(slot_a[i])];
                const int hbu = hub_id[static_cast<std::size_t>(slot_b[i])];
                for (std::size_t v : adj[u]) {
                    if (v <= u || v < P || removed(v)) continue;
                    const auto it = local_idx.find(v);
                    if (it == local_idx.end()) continue;
                    const std::size_t j = it->second;
                    if (v < P + S) {
                        const int hav = hub_id[static_cast<std::size_t>(slot_a[j])];
                        const int hbv = hub_id[static_cast<std::size_t>(slot_b[j])];
                        if (hau != hav && hau != hbv && hbu != hav && hbu != hbv) {
                            add_hedge(hau, hav, std::numeric_limits<std::size_t>::max(), false);
                            add_hedge(hbu, hbv, std::numeric_limits<std::size_t>::max(), false);
                        }
                    } else {
                        const int hv = hub_id[static_cast<std::size_t>(slot_a[j])];
                        if (hau != hv && hbu != hv) {
                            add_hedge(hau, hv, std::numeric_limits<std::size_t>::max(), false);
                            add_hedge(hbu, hv, std::numeric_limits<std::size_t>::max(), false);
                        }
                    }
                }
            }
        }

        std::vector<std::vector<std::pair<int, int>>> hadj(static_cast<std::size_t>(nv));
        for (std::size_t ei = 0; ei < hedges.size(); ++ei) {
            hadj[static_cast<std::size_t>(hedges[ei].u)].push_back({hedges[ei].v, static_cast<int>(ei)});
            hadj[static_cast<std::size_t>(hedges[ei].v)].push_back({hedges[ei].u, static_cast<int>(ei)});
        }

        // Iterative Tarjan biconnected components on H (O(V + E), zero recursion).
        std::vector<int> disc(static_cast<std::size_t>(nv), -1);
        std::vector<int> low(static_cast<std::size_t>(nv), 0);
        std::vector<uint8_t> edge_pushed(hedges.size(), 0);
        std::vector<int> estack;
        std::vector<std::vector<int>> blocks;
        int timer = 0;

        struct Frame {
            int u = 0;
            int parent_edge = -1;
            std::size_t next_idx = 0;
        };
        std::vector<Frame> call_stack;
        for (int start = 0; start < nv; ++start) {
            if (disc[static_cast<std::size_t>(start)] >= 0) continue;
            disc[static_cast<std::size_t>(start)] = low[static_cast<std::size_t>(start)] = timer++;
            call_stack.push_back({start, -1, 0});
            while (!call_stack.empty()) {
                Frame& fr = call_stack.back();
                const int u = fr.u;
                const auto& nbrs = hadj[static_cast<std::size_t>(u)];
                if (fr.next_idx < nbrs.size()) {
                    const auto [v, ei] = nbrs[fr.next_idx++];
                    if (ei == fr.parent_edge) continue;
                    if (disc[static_cast<std::size_t>(v)] < 0) {
                        edge_pushed[static_cast<std::size_t>(ei)] = 1;
                        estack.push_back(ei);
                        disc[static_cast<std::size_t>(v)] = low[static_cast<std::size_t>(v)] = timer++;
                        call_stack.push_back({v, ei, 0});
                    } else if (disc[static_cast<std::size_t>(v)] < disc[static_cast<std::size_t>(u)]) {
                        if (!edge_pushed[static_cast<std::size_t>(ei)]) {
                            edge_pushed[static_cast<std::size_t>(ei)] = 1;
                            estack.push_back(ei);
                        }
                        low[static_cast<std::size_t>(u)] =
                            std::min(low[static_cast<std::size_t>(u)], disc[static_cast<std::size_t>(v)]);
                    }
                } else {
                    const int pe = fr.parent_edge;
                    const int child = fr.u;
                    call_stack.pop_back();
                    if (!call_stack.empty()) {
                        const int parent = call_stack.back().u;
                        low[static_cast<std::size_t>(parent)] =
                            std::min(low[static_cast<std::size_t>(parent)], low[static_cast<std::size_t>(child)]);
                        if (low[static_cast<std::size_t>(child)] >= disc[static_cast<std::size_t>(parent)]) {
                            std::vector<int> blk;
                            while (!estack.empty()) {
                                const int top_e = estack.back();
                                estack.pop_back();
                                blk.push_back(top_e);
                                if (top_e == pe) break;
                            }
                            if (!blk.empty()) blocks.push_back(std::move(blk));
                        }
                    }
                }
            }
            if (!estack.empty()) {
                blocks.push_back(std::move(estack));
                estack.clear();
            }
        }

        if (blocks.size() < 2) continue;

        // Build block-cut incidence and iteratively peel dead leaf cycles (O(V + E)).
        const std::size_t nb = blocks.size();
        std::vector<std::vector<int>> block_verts(nb);
        std::vector<std::vector<std::size_t>> vert_blocks(static_cast<std::size_t>(nv));
        std::vector<int> v_mark(static_cast<std::size_t>(nv), -1);
        for (std::size_t bi = 0; bi < nb; ++bi) {
            for (int ei : blocks[bi]) {
                for (int v : {hedges[static_cast<std::size_t>(ei)].u, hedges[static_cast<std::size_t>(ei)].v}) {
                    if (v_mark[static_cast<std::size_t>(v)] != static_cast<int>(bi)) {
                        v_mark[static_cast<std::size_t>(v)] = static_cast<int>(bi);
                        block_verts[bi].push_back(v);
                        vert_blocks[static_cast<std::size_t>(v)].push_back(bi);
                    }
                }
            }
        }
        std::vector<int> vert_live_deg(static_cast<std::size_t>(nv), 0);
        for (int v = 0; v < nv; ++v) vert_live_deg[static_cast<std::size_t>(v)] = static_cast<int>(vert_blocks[static_cast<std::size_t>(v)].size());

        std::vector<uint8_t> block_dead(nb, 0);
        std::vector<uint8_t> block_queued(nb, 0);
        std::vector<std::size_t> bqueue;
        for (std::size_t bi = 0; bi < nb; ++bi) {
            bqueue.push_back(bi);
            block_queued[bi] = 1;
        }

        while (!bqueue.empty()) {
            const std::size_t bi = bqueue.back();
            bqueue.pop_back();
            block_queued[bi] = 0;
            if (block_dead[bi]) continue;

            // Find cut-vertices still connecting this block to other live blocks.
            int cut_v = -1;
            int cut_count = 0;
            for (int v : block_verts[bi]) {
                if (vert_live_deg[static_cast<std::size_t>(v)] > 1) {
                    cut_v = v;
                    ++cut_count;
                    if (cut_count > 1) break;
                }
            }
            if (cut_count != 1) continue;

            // Must have no anchors strictly outside cut_v.
            bool has_interior_anchor = false;
            for (int v : block_verts[bi]) {
                if (v != cut_v && v_anchor[static_cast<std::size_t>(v)]) {
                    has_interior_anchor = true;
                    break;
                }
            }
            if (has_interior_anchor) continue;

            // Collect prunable copper elements strictly owned by this ring block.
            bool block_locked = false;
            std::vector<std::size_t> b_elems;
            const int b_stamp = ++cur_stamp;
            for (int ei : blocks[bi]) {
                const HEdge& he = hedges[static_cast<std::size_t>(ei)];
                if (he.locked) {
                    block_locked = true;
                    break;
                }
                if (he.elem != std::numeric_limits<std::size_t>::max()) {
                    if (!prunable(he.elem)) {
                        block_locked = true;
                        break;
                    }
                    if (elem_stamp[he.elem] != b_stamp) {
                        elem_stamp[he.elem] = b_stamp;
                        b_elems.push_back(he.elem);
                    }
                }
            }
            if (block_locked || b_elems.empty()) continue;

            for (int v : block_verts[bi]) {
                if (v == cut_v || static_cast<std::size_t>(v) >= hub_vias.size()) continue;
                for (std::size_t ve : hub_vias[static_cast<std::size_t>(v)]) {
                    if (!prunable(ve)) {
                        block_locked = true;
                        break;
                    }
                    if (elem_stamp[ve] != b_stamp) {
                        elem_stamp[ve] = b_stamp;
                        b_elems.push_back(ve);
                    }
                }
                if (block_locked) break;
            }
            if (block_locked) continue;

            // Safety bridge check on the exact element adjacency graph: removing b_elems must not
            // disconnect its outside neighbours from one another.
            const int nout_stamp = ++cur_stamp;
            std::vector<std::size_t> nout;
            for (std::size_t e : b_elems) {
                for (std::size_t o : adj[e]) {
                    if (removed(o) || elem_stamp[o] == b_stamp || elem_stamp[o] == nout_stamp) continue;
                    elem_stamp[o] = nout_stamp;
                    nout.push_back(o);
                }
            }
            bool bridge_safe = true;
            if (nout.size() >= 2) {
                const int seen_stamp = ++cur_stamp;
                std::vector<std::size_t> bfs{nout[0]};
                elem_stamp[nout[0]] = seen_stamp;
                for (std::size_t head = 0; head < bfs.size(); ++head) {
                    const std::size_t cur = bfs[head];
                    for (std::size_t o : adj[cur]) {
                        if (elem_stamp[o] == nout_stamp) {
                            elem_stamp[o] = seen_stamp;
                            bfs.push_back(o);
                        }
                    }
                }
                bridge_safe = (bfs.size() == nout.size());
            }
            if (!bridge_safe) continue;

            // Prune this dead leaf cycle or leaf bridge block.
            for (std::size_t e : b_elems) remove(e, Removal::Dangling);
            pass_removed = true;
            block_dead[bi] = 1;
            for (int v : block_verts[bi]) --vert_live_deg[static_cast<std::size_t>(v)];
            if (vert_live_deg[static_cast<std::size_t>(cut_v)] == 1) {
                for (std::size_t nb_i : vert_blocks[static_cast<std::size_t>(cut_v)]) {
                    if (!block_dead[nb_i] && !block_queued[nb_i]) {
                        bqueue.push_back(nb_i);
                        block_queued[nb_i] = 1;
                    }
                }
            }
        }
        }  // end pruned_comps loop

        if (!pass_removed) break;
        peel_loose();
        uf = build_components();
    }

    std::vector<int> members(E, 0);
    for (std::size_t e = 0; e < E; ++e)
        if (!removed(e) && net_of[e] >= 0) ++members[static_cast<std::size_t>(uf.find(static_cast<int>(e)))];
    std::vector<int> id(E, -1);
    auto group_of = [&](std::size_t e) {
        if (removed(e) || net_of[e] < 0) return -1;
        const auto r = static_cast<std::size_t>(uf.find(static_cast<int>(e)));
        if (members[r] < 2) return -1;
        if (id[r] < 0) id[r] = ec.groups++;
        return id[r];
    };
    ec.pad_group.resize(P);
    ec.seg_group.resize(S);
    ec.via_group.resize(V);
    for (std::size_t i = 0; i < P; ++i) ec.pad_group[i] = group_of(i);
    for (std::size_t s = 0; s < S; ++s) ec.seg_group[s] = group_of(P + s);
    for (std::size_t v = 0; v < V; ++v) ec.via_group[v] = group_of(P + S + v);
    ec.group_pour.assign(static_cast<std::size_t>(ec.groups), 0);
    for (std::size_t e = P; e < E; ++e)
        if (!removed(e) && pours[e] > 0) {
            const int g = group_of(e);
            if (g >= 0) ec.group_pour[static_cast<std::size_t>(g)] = 1;
        }
    return ec;
}

Board board_as_written(const Board& b, const RouteResult& r) {
    if (r.fixed_wire_removed.empty() && r.fixed_via_removed.empty()) return b;
    Board out = b;
    out.fixed_wires.clear();
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        if (i >= r.fixed_wire_removed.size() || !r.fixed_wire_removed[i]) {
            out.fixed_wires.push_back(b.fixed_wires[i]);
            continue;
        }
        for (const auto& [src, part] : r.fixed_wire_kept_parts)
            if (src == static_cast<int>(i)) out.fixed_wires.push_back(part);
    }
    out.fixed_vias.clear();
    for (std::size_t i = 0; i < b.fixed_vias.size(); ++i)
        if (i >= r.fixed_via_removed.size() || !r.fixed_via_removed[i]) out.fixed_vias.push_back(b.fixed_vias[i]);
    return out;
}

void apply_removals(const Board& b, const ExistingCopper& ec, std::vector<FixedWire>& wires, std::vector<FixedVia>& vias,
                    RouteResult& res) {
    const bool any = std::any_of(ec.seg_removed.begin(), ec.seg_removed.end(), [](Removal r) { return r != Removal::Kept; }) ||
                     std::any_of(ec.via_removed.begin(), ec.via_removed.end(), [](Removal r) { return r != Removal::Kept; });
    wires = b.fixed_wires;
    vias = b.fixed_vias;
    res.fixed_wire_removed.clear();
    res.fixed_via_removed.clear();
    res.fixed_wire_kept_parts.clear();
    res.removed_copper.clear();
    if (!any) return;
    res.fixed_wire_removed.assign(b.fixed_wires.size(), 0);
    res.fixed_via_removed.assign(b.fixed_vias.size(), 0);
    std::map<std::pair<int, int>, RemovedCopper> tally;  // (net, reason)
    auto entry = [&](int net, Removal why) -> RemovedCopper& {
        RemovedCopper& r = tally[{net, static_cast<int>(why)}];
        r.net = net;
        r.why = why == Removal::Rerouted ? "rerouted" : "dangling";
        return r;
    };
    wires.clear();
    std::size_t s = 0;
    for (std::size_t i = 0; i < b.fixed_wires.size(); ++i) {
        const FixedWire& w = b.fixed_wires[i];
        std::size_t s0 = s;
        while (s < ec.segs.size() && ec.segs[s].wire == static_cast<int>(i)) ++s;
        bool some = false, all = s > s0;
        for (std::size_t t = s0; t < s; ++t) {
            const bool gone = ec.seg_removed[t] != Removal::Kept;
            some |= gone;
            all &= gone;
            if (gone) {
                RemovedCopper& r = entry(w.net, ec.seg_removed[t]);
                ++r.segments;
                r.length_um += norm(ec.segs[t].b - ec.segs[t].a);
            }
        }
        if (!some) {
            wires.push_back(w);
            continue;
        }
        res.fixed_wire_removed[i] = 1;
        if (all) continue;
        // The runs of consecutive kept pieces become wires of their own.
        FixedWire part{w.net, w.layer, w.width, {}};
        auto flush = [&]() {
            if (part.pts.size() >= 2) {
                wires.push_back(part);
                res.fixed_wire_kept_parts.push_back({static_cast<int>(i), part});
            }
            part.pts.clear();
        };
        for (std::size_t t = s0; t < s; ++t) {
            if (ec.seg_removed[t] != Removal::Kept) {
                flush();
                continue;
            }
            if (part.pts.empty()) part.pts.push_back(ec.segs[t].a);
            part.pts.push_back(ec.segs[t].b);
        }
        flush();
    }
    vias.clear();
    for (std::size_t v = 0; v < b.fixed_vias.size(); ++v) {
        if (ec.via_removed[v] == Removal::Kept) {
            vias.push_back(b.fixed_vias[v]);
            continue;
        }
        res.fixed_via_removed[v] = 1;
        ++entry(b.fixed_vias[v].net, ec.via_removed[v]).vias;
    }
    for (const auto& [key, r] : tally) res.removed_copper.push_back(r);
}

}  // namespace kr::detail
