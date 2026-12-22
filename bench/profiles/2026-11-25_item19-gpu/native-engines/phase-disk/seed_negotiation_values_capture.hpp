// SPDX-License-Identifier: AGPL-3.0-or-later
// Included inside stamp_net after all writes, before clearing the per-net marks.
static std::ofstream values("values.bin", std::ios::binary), dictionary("dictionary.bin", std::ios::binary);
using Tile = std::array<uint16_t,128>;
static std::unordered_map<std::string,uint32_t> codes;
auto word = [&](uint32_t w) { values.write(reinterpret_cast<const char*>(&w),sizeof(w)); };
auto intern = [&](const Tile& counts) {
    std::string bytes(reinterpret_cast<const char*>(counts.data()),sizeof(counts));
    auto [entry,fresh] = codes.try_emplace(bytes,static_cast<uint32_t>(codes.size()));
    if (fresh) dictionary.write(bytes.data(),bytes.size());
    return entry->second;
};
if (codes.empty()) {
    values.exceptions(std::ios::badbit | std::ios::failbit);
    dictionary.exceptions(std::ios::badbit | std::ios::failbit);
    intern(Tile{});
}
if (nl_ != 4) throw std::logic_error("value diagnostic requires four layers");
std::vector<int> changed;
for (auto i : stamp_touched_) {
    auto c = i % layer_cells_;
    changed.push_back(blk_idx(c % nx_, c / nx_));
}
std::sort(changed.begin(), changed.end());
changed.erase(std::unique(changed.begin(), changed.end()),changed.end());
word(map_epoch_);
word(changed.size());
for (int block : changed) {
    Tile layers[4]{};
    int nonzero = 0, margin_nonzero = 0;
    for (int dy=0; dy<8; ++dy) {
        int y = 8*(block / blk_nx_) + dy;
        for (int dx=0; dx<8; ++dx) {
            int x = 8*(block % blk_nx_) + dx;
            if (x>=nx_ || y>=ny_) continue;
            auto c = static_cast<std::size_t>(y)*nx_ + x;
            int mx = 0, occupied_layers = 0;
            for (int l=0; l<4; ++l) {
                auto i = l*layer_cells_+c;
                uint16_t a=count_[i], b=count_m_[i];
                layers[l][dy*8+dx] = a;
                layers[l][64+dy*8+dx] = b;
                mx=std::max(mx,int(a));
                occupied_layers += b!=0;
            }
            if (mx!=site_occ_[c] || occupied_layers!=site_m_nz_[c])
                throw std::logic_error("derived column differs");
            nonzero += mx!=0;
            margin_nonzero += occupied_layers!=0;
        }
    }
    if (nonzero!=blk_nz_[block] || margin_nonzero!=blk_nz_m_[block])
        throw std::logic_error("derived block differs");
    word(block);
    for (const auto& layer : layers) word(intern(layer));
}
