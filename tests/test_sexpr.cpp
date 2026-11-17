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
