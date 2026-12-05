// SPDX-License-Identifier: AGPL-3.0-or-later
#include "forward_vectors.hpp"

// Exercise the cold packet's native vector encoder and portable decode kernel.
// Each independent first command gets a fresh encoder and no previous packet.
static void wire_round_trip(std::vector<uint>& dense, const std::vector<uint>& bounds) {
    forward_vectors::Encoder encoder;
    auto wire = encoder.pack(dense);
    if (bounds[8] != dense[15]/8 || bounds[10] || bounds[15] || wire.at(0) != 1)
        throw std::runtime_error("unexpected cold heuristic or vector layout");
    wire.insert(wire.end(), bounds.begin(), bounds.end());
    auto file = output("wire");
    write_words(file, wire.data(), wire.size());
    file.close();

    const auto tiles = dense[15]/8, halos = dense[12];
    const auto copies = dense[17] && !dense[16] ? dense[5] : 1;
    const auto groups = tiles*38 + halos*copies + (wire[2]+2*halos+63)/64;
    std::vector<uint> decoded(dense.size(), 0xdeadbeef);
    for (blockIdx.x=0; blockIdx.x<groups; ++blockIdx.x)
        for (threadIdx.x=0; threadIdx.x<64; ++threadIdx.x)
            decode_vectors(wire.data(), wire.data(), decoded.data(), nullptr);
    if (decoded != dense) throw std::runtime_error("union packet decode mismatch");
    dense.swap(decoded);
}
