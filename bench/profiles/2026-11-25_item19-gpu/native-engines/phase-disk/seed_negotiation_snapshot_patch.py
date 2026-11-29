"""Instrument the pinned one-worker Windows full-tile video router."""
from pathlib import Path
import sys


def patch(root):
    def replace(name, old, new):
        f = root / 'src' / name
        s = f.read_text()
        if s.count(old) != 1:
            raise ValueError(f'{name}: expected exactly one {old!r}')
        f.write_text(s.replace(old, new))

    replace('router_internal.hpp', '    long long map_epoch_ = 0;', '''    long long map_epoch_ = 0;
    int snapshot_sequence_ = 0, snapshot_batch_ = 0;
    int snapshot_solo_ = -1;
    std::vector<long long> snapshot_tile_epoch_;
    std::ostream& snapshot_log();''')
    n = 'router_negotiate.cpp'
    replace(n, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include <fstream>')
    replace(n, 'void GridRouter::stamp_net(int net, int delta) {', '''std::ostream& GridRouter::snapshot_log() {
    // One process, one board, one worker. Any short write invalidates this trial.
    static std::ofstream out("snapshot.tsv", std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    return out;
}

void GridRouter::stamp_net(int net, int delta) {''')
    replace(n, '    for (std::size_t i : stamp_touched_) stamp_mark_[i] = 0;', '''    const int cols = (nx_ + 7) / 8, rows = (ny_ + 7) / 8;
    if (snapshot_tile_epoch_.empty()) snapshot_tile_epoch_.resize(std::size_t(cols) * rows * nl_);
    auto& out = snapshot_log();
    out << "S " << map_epoch_ << ' ' << net << ' ' << delta << ' ' << snapshot_batch_;
    for (std::size_t i : stamp_touched_) {
        const auto cell = i % layer_cells_;
        const auto tile = ((i / layer_cells_) * rows + (cell / nx_) / 8) * cols + (cell % nx_) / 8;
        if (snapshot_tile_epoch_[tile] != map_epoch_) {
            snapshot_tile_epoch_[tile] = map_epoch_;
            out << ' ' << tile;
        }
        stamp_mark_[i] = 0;
    }
    out << '\\n';''')
    replace(n, '        route_pass_at_once(todo);','        throw std::logic_error("snapshot ledger requires ordinary negotiation batches");')
    replace(n, '        for (int n : batch) stamp_net(n, -1);','''        snapshot_batch_ = ++snapshot_sequence_;
        auto& trace = snapshot_log();
        trace << "B " << snapshot_batch_ << ' ' << pass_index_ << ' ' << batch_index << ' ' << map_epoch_;
        for (int n : batch) trace << ' ' << n;
        trace << '\\n';
        for (int n : batch) stamp_net(n, -1);
        trace << "R " << snapshot_batch_ << ' ' << map_epoch_ << '\\n';''')
    replace(n, '                route_batch_net(c0, batch, k);','''                snapshot_solo_ = batch[k];
                route_batch_net(c0, batch, k);
                snapshot_solo_ = -1;''')
    replace(n, '        ++batch_index;', '''        trace << "E " << snapshot_batch_ << ' ' << map_epoch_ << '\\n';
        snapshot_batch_ = 0;
        ++batch_index;''')
    replace('router_search.cpp', '    const unsigned ordinal = patch_ordinal_++;','''    const unsigned ordinal = patch_ordinal_++;
    const int reach = search_read_reach();
    if (!ordinal) snapshot_log() << "G " << nx_ << ' ' << ny_ << ' ' << nl_ << ' ' << reach << '\\n';
    snapshot_log() << "W " << ordinal << ' ' << map_epoch_ << ' ' << net << ' ' << snapshot_batch_
                   << ' ' << snapshot_solo_ << ' ' << std::max(0, rx0-reach) << ' ' << std::max(0, ry0-reach)
                   << ' ' << std::min(nx_-1, rx1+reach) << ' ' << std::min(ny_-1, ry1+reach) << '\\n';''')

if __name__ == '__main__':
    patch(Path(sys.argv[1]))
