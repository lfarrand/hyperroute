// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include "kr/sexpr.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;

TEST_CASE("sexpr parses nested lists and Specctra atoms", "[sexpr]") {
    SNode n = parse_sexpr("(pcb x\n (pin Rect[T]Pad_600x1550_um 1 -1.5e3 2000)\n (via \"Via[0-1]_600:300_um\"))");
    REQUIRE(n.is_list);
    CHECK(n.head() == "pcb");
    CHECK(n.atom_at(1) == "x");
    const SNode* pin = n.find("pin");
    REQUIRE(pin);
    CHECK(pin->atom_at(1) == "Rect[T]Pad_600x1550_um");
    CHECK(pin->number_at(3) == -1500.0);
    CHECK(pin->line == 2);
    const SNode* via = n.find("via");
    REQUIRE(via);
    CHECK(via->items[1].quoted);
    CHECK(via->atom_at(1) == "Via[0-1]_600:300_um");
    CHECK(n.find("missing") == nullptr);
    CHECK(n.find_all("pin").size() == 1);
    CHECK(n.size() == 4);
}

TEST_CASE("sexpr handles string_quote including the unbalanced quote form", "[sexpr]") {
    SNode n = parse_sexpr("(pcb (parser (string_quote \")) (net \"A B (c)\"))");
    CHECK(n.find("parser")->find("string_quote")->atom_at(1) == "\"");
    CHECK(n.find("net")->atom_at(1) == "A B (c)");

    SNode m = parse_sexpr("(pcb (parser (string_quote ')) (net 'x \"y'))");
    CHECK(m.find("net")->atom_at(1) == "x \"y");
}

TEST_CASE("sexpr quoted strings may span lines", "[sexpr]") {
    SNode n = parse_sexpr("(a \"x\ny\" b)");
    CHECK(n.atom_at(1) == "x\ny");
    CHECK(n.items[2].line == 2);
}

TEST_CASE("sexpr reports malformed input with line numbers", "[sexpr]") {
    CHECK_THROWS_WITH(parse_sexpr(""), ContainsSubstring("empty input"));
    CHECK_THROWS_WITH(parse_sexpr("   \n "), ContainsSubstring("empty input"));
    CHECK_THROWS_WITH(parse_sexpr("abc"), ContainsSubstring("expected '('"));
    CHECK_THROWS_WITH(parse_sexpr("(a (b)"), ContainsSubstring("unterminated list"));
    CHECK_THROWS_WITH(parse_sexpr("(a \"b)"), ContainsSubstring("unterminated quoted string"));
    CHECK_THROWS_WITH(parse_sexpr("(a) (b)"), ContainsSubstring("after top-level"));
    try {
        parse_sexpr("(a\n\n(b");
        FAIL("should throw");
    } catch (const ParseError& e) {
        CHECK(e.line() == 3);
    }
    std::string deep(513, '(');
    deep += std::string(513, ')');
    CHECK_THROWS_WITH(parse_sexpr(deep), ContainsSubstring("nesting too deep"));
    std::string ok(512, '(');
    ok += std::string(512, ')');
    CHECK_NOTHROW(parse_sexpr(ok));
    deep = std::string(100000, '(');  // far beyond the cap: must throw, not overflow the stack
    CHECK_THROWS_WITH(parse_sexpr(deep), ContainsSubstring("nesting too deep"));
}

TEST_CASE("sexpr accessors validate their arguments", "[sexpr]") {
    SNode n = parse_sexpr("(a b (c) 12x)");
    CHECK_THROWS_WITH(n.atom_at(9), ContainsSubstring("missing item"));
    CHECK_THROWS_WITH(n.atom_at(2), ContainsSubstring("should be an atom"));
    CHECK_THROWS_WITH(n.number_at(3), ContainsSubstring("expected a number"));
    SNode atom;
    CHECK(atom.head().empty());
    SNode list = parse_sexpr("((x) y)");
    CHECK(list.head().empty());
}

TEST_CASE("parse_number accepts only complete finite numbers", "[sexpr]") {
    double v = 0;
    CHECK(parse_number("12.5", v));
    CHECK(v == 12.5);
    CHECK(parse_number("-3e2", v));
    CHECK(v == -300);
    CHECK_FALSE(parse_number("", v));
    CHECK_FALSE(parse_number("1x", v));
    CHECK_FALSE(parse_number("inf", v));
    CHECK_FALSE(parse_number("nan", v));
    CHECK_FALSE(parse_number("1e999", v));
    CHECK_FALSE(parse_number(std::string(70, '1'), v));
}

namespace {
// The atom at index i of a (pins ...) list and the hyphen it says separates its two ids.
struct Ref {
    std::string atom;
    int dash;
    bool quoted;
    bool operator==(const Ref&) const = default;
};
std::vector<Ref> pins_of(const std::string& text) {
    SNode n = parse_sexpr(text);
    std::vector<Ref> out;
    for (std::size_t i = 1; i < n.size(); ++i) out.push_back({n.atom_at(i), n.items[i].pin_dash, n.items[i].quoted});
    return out;
}
}  // namespace

TEST_CASE("sexpr reads a pin reference with a quoted id as one atom", "[sexpr][pinref]") {
    // The forms KiCad 10.0.8 writes (plan item 37): a quoted component id, a quoted pin id, both.
    CHECK(pins_of("(pins BDM_PORT101-26 \"TA-101\"-1)") ==
          std::vector<Ref>{{"BDM_PORT101-26", -1, false}, {"TA-101-1", 6, true}});
    CHECK(pins_of("(pins \"TA-101\"-1 P1-\"A-1\" U1-6)") ==
          std::vector<Ref>{{"TA-101-1", 6, true}, {"P1-A-1", 2, true}, {"U1-6", -1, false}});
    CHECK(pins_of("(pins \"R 7\"-\"A-1\" -X-1 P1-\"B 2\")") ==
          std::vector<Ref>{{"R 7-A-1", 3, true}, {"-X-1", -1, false}, {"P1-B 2", 2, true}});
    // Parentheses inside either quoted id belong to it.
    CHECK(pins_of("(pins \"J(1)\"-\"(a)\" U1-\"p)\")") == std::vector<Ref>{{"J(1)-(a)", 4, true}, {"U1-p)", 2, true}});
    // A bare id may itself hold or start with a hyphen: the quoted one says where the split is.
    CHECK(pins_of("(pins \"R\"--2 A-B-\"C\" \"R\"-1-2)") ==
          std::vector<Ref>{{"R--2", 1, true}, {"A-B-C", 3, true}, {"R-1-2", 1, true}});
    // Empty ids are kept as written.
    CHECK(pins_of("(pins \"\"-1 U1-\"\" \"R\"-)") == std::vector<Ref>{{"-1", 0, true}, {"U1-", 2, true}, {"R-", 1, true}});
    // The reference directly before a parenthesis or the end of the list.
    CHECK(pins_of("(pins \"TA-101\"-1)") == std::vector<Ref>{{"TA-101-1", 6, true}});
    CHECK(pins_of("(pins U1-\"A 1\")") == std::vector<Ref>{{"U1-A 1", 2, true}});
    SNode nested = parse_sexpr("(net N (pins \"T-1\"-\"2\"(x)))");
    CHECK(nested.find("pins")->atom_at(1) == "T-1-2");
    CHECK(nested.find("pins")->items[2].is_list);
}

TEST_CASE("sexpr leaves every other quote as it was", "[sexpr][pinref]") {
    // Bare and wholly quoted references carry no split.
    CHECK(pins_of("(pins U1-2 \"U1-2\" -X--2)") == std::vector<Ref>{{"U1-2", -1, false}, {"U1-2", -1, true}, {"-X--2", -1, false}});
    // KiCad writes the reference Q"1 bare: a quote that does not follow a hyphen is a character.
    CHECK(pins_of("(pins Q\"1-1 R4-1 Q\"1-2)") ==
          std::vector<Ref>{{"Q\"1-1", -1, false}, {"R4-1", -1, false}, {"Q\"1-2", -1, false}});
    // A quote after a hyphen that does not close a whole id is a character too: no closing
    // quote, one that closes on a later line, and one with text after it.
    CHECK(pins_of("(pins U1-\"A)") == std::vector<Ref>{{"U1-\"A", -1, false}});
    CHECK(pins_of("(pins U1-\"A\nB\")") == std::vector<Ref>{{"U1-\"A", -1, false}, {"B\"", -1, false}});
    CHECK(pins_of("(pins U1-\"A\"x U1-\"A\"-1)") == std::vector<Ref>{{"U1-\"A\"x", -1, false}, {"U1-\"A\"-1", -1, false}});
    CHECK(pins_of("(pins U1-\")") == std::vector<Ref>{{"U1-\"", -1, false}});
    // A leading hyphen is an (empty) component id like any other; and of two quotes after
    // hyphens only the one that closes at the end of the token opens a pin id.
    CHECK(pins_of("(pins -\"A\" x-\"y\"-\"z\")") == std::vector<Ref>{{"-A", 0, true}, {"x-\"y\"-z", 5, true}});
    // After a quoted component id the same holds for its pin: the quote stays in the pin id.
    CHECK(pins_of("(pins \"R\"-\"A 1)") == std::vector<Ref>{{"R-\"A", 1, true}, {"1", -1, false}});
    CHECK(pins_of("(pins \"R\"-\"A\"x)") == std::vector<Ref>{{"R-\"A\"x", 1, true}});
    // A quoted string followed by anything but a hyphen ends there, as before.
    CHECK(pins_of("(pins \"a\"b \"c\" -1 \"d\"\"e\")") ==
          std::vector<Ref>{{"a", -1, true}, {"b", -1, false}, {"c", -1, true}, {"-1", -1, false}, {"d", -1, true}, {"e", -1, true}});
    // Line numbers still count through a multi-line quoted id with a pin after it.
    SNode n = parse_sexpr("(pins \"a\nb\"-1\n x)");
    CHECK(n.atom_at(1) == "a\nb-1");
    CHECK(n.items[1].pin_dash == 3);
    CHECK(n.items[2].line == 3);
    // An unterminated quoted id is still an error, and a hyphen at the very end is not read past.
    CHECK_THROWS_WITH(parse_sexpr("(pins \"TA-101-1)"), ContainsSubstring("unterminated quoted string"));
    CHECK_THROWS_WITH(parse_sexpr("(pins \"R\"-"), ContainsSubstring("unterminated list"));
    CHECK_THROWS_WITH(parse_sexpr("(pins \"R\"-\""), ContainsSubstring("unterminated list"));
    CHECK_THROWS_WITH(parse_sexpr("(pins R-\""), ContainsSubstring("unterminated list"));
}

TEST_CASE("sexpr pin references follow string_quote", "[sexpr][pinref]") {
    SNode n = parse_sexpr("(pcb (parser (string_quote ')) (pins 'T-1'-2 U1-'A 1' U1-\"A-1\" \"T\"-1))");
    const SNode* pins = n.find("pins");
    REQUIRE(pins);
    CHECK(pins->atom_at(1) == "T-1-2");
    CHECK(pins->items[1].pin_dash == 3);
    CHECK(pins->atom_at(2) == "U1-A 1");
    CHECK(pins->items[2].pin_dash == 2);
    CHECK(pins->atom_at(3) == "U1-\"A-1\"");  // '"' is no longer the quote: an ordinary character
    CHECK(pins->items[3].pin_dash == -1);
    CHECK(pins->atom_at(4) == "\"T\"-1");
    CHECK(pins->items[4].pin_dash == -1);
}
