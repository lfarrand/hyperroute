// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/sexpr.hpp"

#include <cerrno>
#include <cstdlib>
#include <string>

namespace kr {

namespace {
const std::string kEmpty;

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

class Reader {
public:
    explicit Reader(std::string_view t) : text_(t) {}

    SNode read_top() {
        skip_space();
        if (pos_ >= text_.size()) throw ParseError("empty input", line_);
        if (text_[pos_] != '(') throw ParseError("expected '('", line_);
        SNode root = read_list();
        skip_space();
        if (pos_ < text_.size()) throw ParseError("unexpected data after top-level list", line_);
        return root;
    }

private:
    std::string_view text_;
    std::size_t pos_ = 0;
    int line_ = 1;
    char quote_ = '"';
    int depth_ = 0;
    std::size_t nodes_left_ = 4000000;
    // Real DSN files nest < 20 deep. The reader recurses per level, so keep the cap well
    // inside a 1 MB default stack (Windows) to reject hostile input instead of crashing.
    static constexpr int kMaxDepth = 512;

    void skip_space() {
        while (pos_ < text_.size() && is_space(text_[pos_])) {
            if (text_[pos_] == '\n') ++line_;
            ++pos_;
        }
    }

    SNode read_list() {
        // precondition: text_[pos_] == '('
        if (++depth_ > kMaxDepth) throw ParseError("nesting too deep", line_);
        SNode node;
        node.is_list = true;
        node.line = line_;
        ++pos_;
        for (;;) {
            skip_space();
            if (pos_ >= text_.size()) throw ParseError("unterminated list (opened on line " + std::to_string(node.line) + ")", line_);
            char c = text_[pos_];
            if (c == ')') {
                ++pos_;
                --depth_;
                return node;
            }
            if (!nodes_left_) throw ParseError("input.limit: too many records", line_);
            --nodes_left_;
            if (c == '(') {
                node.items.push_back(read_list());
                continue;
            }
            // `(string_quote X)`: X is a single raw character, possibly a quote.
            if (node.items.size() == 1 && !node.items[0].is_list && !node.items[0].quoted &&
                node.items[0].atom == "string_quote") {
                SNode a;
                a.line = line_;
                a.atom = std::string(1, c);
                ++pos_;
                quote_ = c;
                node.items.push_back(std::move(a));
                continue;
            }
            // Only a (pins ...) list combines a component ID and a pin ID.
            node.items.push_back(read_atom(node.head() == "pins"));
        }
    }

    bool at_token_end(std::size_t p) const {
        return p >= text_.size() || is_space(text_[p]) || text_[p] == '(' || text_[p] == ')';
    }

    // Position of the quote that closes a quoted pin id opened at `open` inside a bare token,
    // or npos if this quote is an ordinary character: the id must close on the same line and
    // end the token.
    std::size_t closing_quote_of_pin(std::size_t open) const {
        for (std::size_t p = open + 1; p < text_.size() && text_[p] != '\n'; ++p)
            if (text_[p] == quote_) return at_token_end(p + 1) ? p : std::string_view::npos;
        return std::string_view::npos;
    }

    // The rest of a pin reference after its hyphen at pos_ - 1: a quoted pin id or a bare one.
    void read_pin_id(SNode& a) {
        if (pos_ < text_.size() && text_[pos_] == quote_) {
            std::size_t close = closing_quote_of_pin(pos_);
            if (close != std::string_view::npos) {
                a.atom += text_.substr(pos_ + 1, close - pos_ - 1);
                a.quoted = true;
                pos_ = close + 1;
                return;
            }
        }
        std::size_t start = pos_;
        while (!at_token_end(pos_)) ++pos_;
        a.atom += text_.substr(start, pos_ - start);
    }

    SNode read_atom(bool pin_ref) {
        SNode a;
        a.line = line_;
        if (text_[pos_] == quote_) {
            std::size_t start = ++pos_;
            while (pos_ < text_.size() && text_[pos_] != quote_) {
                if (text_[pos_] == '\n') ++line_;
                ++pos_;
            }
            if (pos_ >= text_.size()) throw ParseError("unterminated quoted string", a.line);
            a.atom = std::string(text_.substr(start, pos_ - start));
            a.quoted = true;
            ++pos_;
            // `"REF"-PIN` and `"REF"-"PIN"`: a quoted component id with its pin.
            if (pin_ref && pos_ < text_.size() && text_[pos_] == '-') {
                a.pin_dash = static_cast<int>(a.atom.size());
                a.atom += '-';
                ++pos_;
                read_pin_id(a);
            }
            return a;
        }
        std::size_t start = pos_;
        while (!at_token_end(pos_)) {
            // `REF-"PIN"`: a bare component id with a quoted pin id.
            if (pin_ref && text_[pos_] == quote_ && pos_ > start && text_[pos_ - 1] == '-' &&
                closing_quote_of_pin(pos_) != std::string_view::npos) {
                a.atom = std::string(text_.substr(start, pos_ - start));
                a.pin_dash = static_cast<int>(a.atom.size()) - 1;
                read_pin_id(a);
                return a;
            }
            ++pos_;
        }
        a.atom = std::string(text_.substr(start, pos_ - start));
        return a;
    }
};
}  // namespace

const std::string& SNode::head() const {
    if (!is_list || items.empty() || items[0].is_list) return kEmpty;
    return items[0].atom;
}

const SNode* SNode::find(std::string_view key) const {
    for (const auto& c : items)
        if (c.is_list && c.head() == key) return &c;
    return nullptr;
}

std::vector<const SNode*> SNode::find_all(std::string_view key) const {
    std::vector<const SNode*> out;
    for (const auto& c : items)
        if (c.is_list && c.head() == key) out.push_back(&c);
    return out;
}

const std::string& SNode::atom_at(std::size_t i) const {
    if (i >= items.size()) throw ParseError("'" + head() + "' is missing item " + std::to_string(i), line);
    if (items[i].is_list) throw ParseError("'" + head() + "' item " + std::to_string(i) + " should be an atom", items[i].line);
    return items[i].atom;
}

double SNode::number_at(std::size_t i) const {
    const std::string& s = atom_at(i);
    double v = 0;
    if (!parse_number(s, v)) throw ParseError("'" + head() + "' expected a number, got '" + s + "'", items[i].line);
    return v;
}

bool parse_number(std::string_view s, double& out) {
    if (s.empty() || s.size() > 64) return false;
    char buf[65];
    s.copy(buf, s.size());
    buf[s.size()] = '\0';
    char* end = nullptr;
    errno = 0;
    double v = std::strtod(buf, &end);
    if (end != buf + s.size() || errno == ERANGE) return false;
    // reject inf/nan spellings that strtod accepts
    for (char c : s)
        if (c == 'n' || c == 'N' || c == 'i' || c == 'I') return false;
    out = v;
    return true;
}

SNode parse_sexpr(std::string_view text) { return Reader(text).read_top(); }

}  // namespace kr
