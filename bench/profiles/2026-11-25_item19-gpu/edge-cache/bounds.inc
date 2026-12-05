// SPDX-License-Identifier: AGPL-3.0-or-later
// Included at the end of GridRouter::allocate_edge_cache in the research build.
const char* shader = std::getenv("HR_EDGE_SHADER");
if (!shader || slots == 0) return;
if (opt_.threads != 1) throw std::runtime_error("edge probe requires --threads 1");
auto begin = std::chrono::steady_clock::now();
const int tiles_x = (nx_ + 15) / 16, tiles_y = (ny_ + 15) / 16;
std::vector<std::vector<int32_t>> bins(static_cast<size_t>(nl_) * tiles_x * tiles_y);
std::vector<int32_t> records;
// Find the integer endpoints whose actual router centers fall in a closed interval.
// A sub-cell outer interval may have lo == hi+1; an edge straddling it still overlaps.
auto cell_bound = [&](double value, bool x_axis, bool upper) {
    int lo = 0, hi = x_axis ? nx_ : ny_;
    while (lo != hi) {
        int mid = lo + (hi - lo) / 2;
        double coord = x_axis ? center(mid, 0).x : center(0, mid).y;
        if (upper ? coord <= value : coord < value) lo = mid + 1;
        else hi = mid;
    }
    return upper ? lo - 1 : lo;
};
auto grid_box = [&](Box b) -> std::array<int32_t,4> {
    if (b.empty()) return {nx_, ny_, -1, -1};
    return {cell_bound(b.x0,true,false),cell_bound(b.y0,false,false),
            cell_bound(b.x1,true,true),cell_bound(b.y1,false,true)};
};
for (const auto& it : items_) {
    using Kind = StaticItem::Kind;
    if (it.kind == Kind::ViaKeepout) continue;
    double gap = std::max(it.clearance,c_def_ + sx_);
    if (it.kind == Kind::Edge) gap = opt_.edge_clearance_um;
    else if (it.kind == Kind::MaskKeepout) gap = it.clearance;
    else if (it.kind == Kind::Keepout || it.kind == Kind::WireKeepout) gap = c_def_ + sx_;
    double need = gap + w_def_ / 2;
    if (need <= 1e-6) continue;
    const auto& shape = it.shape;
    Box raw = shape.bbox();
    if (raw.empty()) continue;
    // Leave a guard above the exact test's 1e-6 um threshold and geometry rounding.
    // Reject coordinates beyond the intended board scale of this research probe.
    if (std::max({std::abs(raw.x0),std::abs(raw.y0),std::abs(raw.x1),std::abs(raw.y1),std::abs(need)}) > 1e8)
        throw std::runtime_error("edge certificate input exceeds coordinate range");
    auto outer = grid_box(raw.inflated(need + 0.01));
    Box inner;
    if (shape.holes.empty()) {
        if (shape.kind == Shape::Kind::Circle || shape.kind == Shape::Kind::Capsule) {
            // A square of half-span 0.7 times the radius fits inside a disk.
            // Sweeping that square along an axis-aligned capsule yields a rectangle.
            inner.add(shape.a);
            if (shape.kind == Shape::Kind::Capsule && (shape.a.x == shape.b.x || shape.a.y == shape.b.y))
                inner.add(shape.b);
            inner = inner.inflated(0.7 * (shape.r + need) - 0.01);
        } else if (shape.kind == Shape::Kind::Polygon && shape.pts.size() == 4) {
            // Recognize the four distinct corners in perimeter order, in either direction.
            unsigned corners = 0;
            bool rect = raw.x1 > raw.x0 && raw.y1 > raw.y0;
            for (int i=0; i<4; ++i) {
                Vec2 pt = shape.pts[i], next = shape.pts[(i+1)%4];
                rect &= (pt.x == raw.x0 || pt.x == raw.x1) && (pt.y == raw.y0 || pt.y == raw.y1);
                rect &= (pt.x == next.x) != (pt.y == next.y);
                corners |= 1u << ((pt.x == raw.x1 ? 1 : 0) + (pt.y == raw.y1 ? 2 : 0));
            }
            if (rect && corners == 15) inner = raw.inflated(0.7 * need - 0.01);
        }
    }
    auto sure = grid_box(inner);
    int owner = (it.kind == Kind::Pad || it.kind == Kind::FixedCopper || it.kind == Kind::MaskKeepout)
                    && it.net >= 0 ? it.net : kBlocked;
    int record = static_cast<int>(records.size()/9);
    records.insert(records.end(),outer.begin(),outer.end());
    records.insert(records.end(),sure.begin(),sure.end());
    records.push_back(owner);
    // Include sources one step outside the candidate bound for inward-facing edges.
    for (int l = (it.layer < 0 ? 0 : it.layer); l < (it.layer < 0 ? nl_ : it.layer + 1); ++l)
        for (int ty=std::max(0,outer[1]-1)/16; ty<=std::min(ny_-1,outer[3]+1)/16; ++ty)
            for (int tx=std::max(0,outer[0]-1)/16; tx<=std::min(nx_-1,outer[2]+1)/16; ++tx)
                bins[(l*tiles_y+ty)*tiles_x+tx].push_back(record);
}
std::vector<int32_t> input(5), offsets{0}, ids;
for (const auto& bin : bins) {
    ids.insert(ids.end(),bin.begin(),bin.end());
    if (ids.size() > INT32_MAX) throw std::runtime_error("too many obstacle references");
    offsets.push_back(static_cast<int32_t>(ids.size()));
}
auto append = [&](int i,const auto& values) {
    if (input.size()+values.size() > INT32_MAX) throw std::runtime_error("edge input too large");
    input[i]=static_cast<int32_t>(input.size());
    input.insert(input.end(),values.begin(),values.end());
};
append(0,edge_slot_);
append(1,offsets);
append(2,ids);
append(3,records);
input[4]=static_cast<int32_t>(input.size());
std::vector<int32_t> out(edge_val_.size());
via_probe::Kernel kernel(shader);
kernel.edges(nx_,ny_,tiles_x,tiles_y,static_cast<uint32_t>(edge_slot_.size()),input,out);
for (size_t i=0; i<out.size(); ++i) edge_val_[i].store(out[i],std::memory_order_relaxed);
if (std::getenv("HR_EDGE_VERIFY")) {
    // Leave the real cache empty. Compare with every first exact CPU query during routing.
    edge_probe_expected_ = std::move(out);
    for (auto& v : edge_val_) v.store(kUnknown,std::memory_order_relaxed);
}
double elapsed = std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
std::cerr << "edge prefill " << slots << " slots " << elapsed << " ms\n";
