// SPDX-License-Identifier: AGPL-3.0-or-later
// Signed one-based indices distinguish writable, occupancy-only and absent tiles.
struct PrefixTileDirectory {
    static constexpr int capacity = 512;
    int x0, y0, width, height;
    short entries[capacity];

    __device__ void build(const unsigned* tiles, int count, const unsigned* halo, int halo_count,
                          int board_width) {
        width = 0;
        if (count <= 0 || halo_count < 0 || count + halo_count > capacity) return;
        const int pitch = (board_width + 7) / 8;
        x0 = pitch;
        y0 = 0x7fffffff;
        int xmax = 0, ymax = 0;
        for (int i = 0; i < count + halo_count; ++i) {
            const unsigned id = i < count ? tiles[i] : halo[i - count];
            int x = int(id % pitch), y = int(id / pitch);
            x0 = min(x0, x);
            y0 = min(y0, y);
            xmax = max(xmax, x);
            ymax = max(ymax, y);
        }
        height = ymax - y0 + 1;
        const int span = xmax - x0 + 1;
        if (span > capacity / height) return;
        width = span;
        for (int i = 0; i < width * height; ++i) entries[i] = 0;
        for (int i = 0; i < count + halo_count; ++i) {
            const unsigned id = i < count ? tiles[i] : halo[i - count];
            const int slot = (int(id / pitch) - y0) * width + int(id % pitch) - x0;
            entries[slot] = short(i < count ? i + 1 : -(i - count + 1));
        }
    }

    __device__ int lookup(int x, int y) const {
        int col = x / 8 - x0, row = y / 8 - y0;
        if (col < 0 || row < 0 || col >= width || row >= height) return 0;
        return entries[row * width + col];
    }
};
