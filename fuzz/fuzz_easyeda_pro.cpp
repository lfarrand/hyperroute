// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/board_input.hpp"
#include "kr/easyeda_pro_reader.hpp"
#include "project_archive.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

extern "C" std::size_t LLVMFuzzerMutate(std::uint8_t*, std::size_t, std::size_t);

extern "C" std::size_t LLVMFuzzerCustomMutator(std::uint8_t* data, std::size_t size, std::size_t limit, unsigned seed) {
    if (seed % 4 == 0 || limit < 256) return LLVMFuzzerMutate(data, size, limit);
    std::string_view bytes(reinterpret_cast<const char*>(data), size);
    // Select a row, including its delimiters. Duplicate, delete or mutate it.
    if (bytes.starts_with("PK")) {
        const auto first = bytes.find("[\"DOCTYPE\"");
        const auto end = bytes.find("PK\001\002");
        bytes = first < end ? bytes.substr(first, end - first) : std::string_view{};
    }
    std::string result(bytes);
    if (result.empty() || seed % 5 == 0) {
        result = seed % 2 ? "[\"DOCTYPE\",\"PCB\",\"1.6\"]\n[\"NET\",\"N\"]\n"
                          : "{\"type\":\"DOCHEAD\"}||{\"docType\":\"PCB\",\"uuid\":\"p\",\"client\":\"a\"}|\n"
                            "{\"type\":\"NET\",\"id\":\"N\",\"ticket\":1}||{}|\n";
    }
    const auto start = result.rfind('\n', seed % result.size()) + 1;
    const auto end = result.find('\n', start);
    const auto count = end == result.npos ? result.size() - start : end - start + 1;
    if (seed % 3 == 0)
        result.insert(start, result.substr(start, count));
    else if (seed % 3 == 1)
        result.erase(start, count);
    else {
        std::memcpy(data, result.data() + start, std::min(count, limit));
        const auto len = LLVMFuzzerMutate(data, std::min(count, limit), limit);
        result.replace(start, count, reinterpret_cast<const char*>(data), len);
    }
    if (result.starts_with('['))
        result = krtest::project_archive("PCB/p", result);
    else if (seed % 7 == 0)
        result = krtest::project_archive("project.eprj3", result);
    const auto n = std::min(result.size(), limit);
    std::memcpy(data, result.data(), n);
    return n;
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size > 131072) return 0;
    try {
        const auto input =
            kr::read_easyeda_pro_input({reinterpret_cast<const char*>(data), size}, "fuzz", {2u << 20, 64, 16384});
        if (!input.board.input || kr::eligibility(*input.board.input, kr::InputOperation::Route).allowed() ||
            input.reference_pads().size() != input.board.pads.size())
            std::abort();
    } catch (const std::invalid_argument& e) {
        if (!std::string_view(e.what()).starts_with("input.")) std::abort();
    } catch (const std::length_error& e) {
        if (!std::string_view(e.what()).starts_with("input.limit")) std::abort();
    }
    return 0;
}
