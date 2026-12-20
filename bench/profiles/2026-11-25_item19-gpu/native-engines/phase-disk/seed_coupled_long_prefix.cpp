// SPDX-License-Identifier: AGPL-3.0-or-later
// Single-thread fixture. The reader verifies the two archive digests before launch.
#include <bit>
#include <charconv>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>

using uint = unsigned;
static_assert(sizeof(uint) == 4 && std::endian::native == std::endian::little);
static uint cap, heap_slots;
static const char* boundary = "kernel";
static int read_x = -1, read_y = -1;

static void record_stop(const char* name, int x, int y) {
    boundary = name;
    read_x = x;
    read_y = y;
}

#include "portable_run.hpp"

static uint number(std::string_view arg) {
    uint value;
    auto [end, error] = std::from_chars(arg.begin(), arg.end(), value);
    if (error != std::errc{} || end != arg.data() + arg.size())
        throw std::runtime_error("invalid integer");
    return value;
}

static std::vector<uint> read_words(const char* name) {
    std::ifstream in;
    in.exceptions(std::ios::badbit | std::ios::failbit);
    in.open(name, std::ios::binary | std::ios::ate);
    std::streamoff bytes = in.tellg();
    if (bytes < 0 || bytes > 16*1024*1024 || bytes%4)
        throw std::runtime_error("invalid fixture size");
    std::vector<uint> words(bytes/4);
    in.seekg(0);
    in.read(reinterpret_cast<char*>(words.data()), bytes);
    return words;
}

static std::ofstream output(const char* name) {
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(name, std::ios::binary);
    return out;
}

static void write_words(std::ostream& out, const uint* data, size_t n) {
    out.write(reinterpret_cast<const char*>(data), n*sizeof(uint));
}

int main(int argc, char** argv) try {
    if (argc != 8) return 2;
    cap = number(argv[1]);
    const uint retained = number(argv[2]);
    if (!cap || cap > 8192 || retained > cap) throw std::runtime_error("invalid cap or retention");
    auto dense = read_words(argv[3]), bound = read_words(argv[4]);
    if (dense.size() < 30 || bound.size() != 16 || bound[10] || bound[15] ||
        dense[5] != 4 || dense[26] > 128) throw std::runtime_error("unexpected fixture");
    const uint keys = dense[26];
    constexpr uint umax = std::numeric_limits<uint>::max();
    if (cap > (umax-keys)/11 || cap > (umax-3)/86) throw std::overflow_error("layout overflow");
    heap_slots = keys + 11*cap; // Includes offers made by a partial final row.
    std::vector<PrefixKey> heap(heap_slots);
    const uint probe_base = 2 + cap*73, mask_base = probe_base + cap*12;
    std::vector<uint> result(mask_base + (cap+3)/4);
    const auto snapshot = dense;
    run_patch(dense.data(), heap.data(), result.data(), bound.data(), bound.data());
    const uint count = result[0];
    if (count > cap || result[1] > empty_queue)
        throw std::runtime_error("invalid result");
    auto out = output(argv[5]);
    write_words(out, result.data(), 2 + 73*count);
    write_words(out, result.data()+probe_base, 12*count);
    write_words(out, result.data()+mask_base, (count+3)/4);
    out.close();
    const uint prefix = 30+2*keys+72+8*dense[5]+3*dense[25]+(2*dense[20]+1)*(2*dense[20]+1)+dense[15]/8;
    auto write_snapshot = [&](uint n, const char* path) {
        auto state = snapshot;
        result[0] = n;
        replay_committed(state.data(), result.data(), prefix);
        auto file = output(path);
        write_words(file, state.data(), state.size());
        file.close();
    };
    write_snapshot(count, argv[6]);
    write_snapshot(std::min(retained, count), argv[7]);
    std::cout << boundary << ' ' << read_x << ' ' << read_y << '\n';
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
