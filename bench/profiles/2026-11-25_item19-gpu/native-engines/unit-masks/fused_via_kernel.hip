// SPDX-License-Identifier: AGPL-3.0-or-later
// Included by the private HIP dispatch adapter generated from via-owners/owner_field.hip.
__global__ void fused_owners(const int32_t* layers, const int32_t* centres, const int2* disk,
                             int32_t* result, uint32_t* signatures, uint32_t nx, uint32_t ny,
                             uint32_t offsets, uint32_t sx, size_t squares) {
    const size_t tid = size_t(blockIdx.x) * blockDim.x + threadIdx.x;
    const size_t square = tid / 16;
    const unsigned lane = threadIdx.x % 16;
    const unsigned x = 4 * (square % sx) + (lane & 3);
    const unsigned y = 4 * (square / sx) + (lane >> 2);
    int32_t owner = -2;
    if (square < squares && x < nx && y < ny) {
        const size_t c = size_t(y)*nx + x;
        owner = centres[c];
        for (unsigned i = 0; i < offsets && owner != -2; ++i) {
            const unsigned xx = x + unsigned(disk[i].x), yy = y + unsigned(disk[i].y);
            if (xx >= nx || yy >= ny) { owner = -2; break; }
            const auto neighbour = layers[size_t(yy)*nx+xx];
            if (owner == -1) owner = neighbour;
            else if (neighbour != -1 && neighbour != owner) owner = -2;
        }
        result[c] = owner;
    }
    unsigned bits = owner == -1 ? ~0u : (owner < 0 ? 0u : (1u << (unsigned(owner) & 31u)));
    for (int offset = 1; offset < 16; offset *= 2) bits |= __shfl_xor(bits, offset, 16);
    if (lane == 0 && square < squares) signatures[square] = bits;
}
