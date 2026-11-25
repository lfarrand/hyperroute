// Insert after FineBackwardHeuristic::build in a capture-only, single-worker router.
static unsigned call = 0;
++call;
const unsigned w = rx1 - rx0 + 1, h = ry1 - ry0 + 1, count = w * h * nl_;
std::ofstream("calls.tsv", std::ios::app) << call << '\t' << net << '\t' << phase_open_.name << '\t'
    << rx0 << '\t' << ry0 << '\t' << w << '\t' << h << '\t' << nl_ << '\t' << hexp << '\t'
    << ok << '\t' << cx.fheur.exhausted() << '\n';
if (call == 8 || call == 12 || call == 38) {
    std::ofstream out("window-" + std::to_string(call) + ".bin", std::ios::binary);
    out.exceptions(std::ios::failbit | std::ios::badbit);
    auto word = [&](uint32_t x) { out.write(reinterpret_cast<const char*>(&x), 4); };
    word(w); word(h); word(nl_); word(cx.no_track_layers); word(p.via >= 0);
    word(static_cast<uint32_t>(hexp)); word(ok); word(cx.fheur.exhausted());
    word(cx.fheur.capture_hash); word(std::bit_cast<uint32_t>(cx.fheur.capture_stop()));
    for (const auto& row : dir_step_) for (float step : row) word(std::bit_cast<uint32_t>(step));
    std::vector<uint32_t> flags(count);
    auto mark = [&](const std::vector<int>& nodes, unsigned bit) {
        for (int n : nodes) {
            int l, x, y;
            decode(n, l, x, y);
            if (x >= rx0 && x <= rx1 && y >= ry0 && y <= ry1)
                flags[(l * h + y - ry0) * w + x - rx0] |= bit;
        }
    };
    mark(sources, 256);
    mark(cx.marked_goals, 512);
    for (int l = 0; l < nl_; ++l) for (int y = ry0; y <= ry1; ++y) for (int x = rx0; x <= rx1; ++x) {
        const int v = idx(l, x, y);
        const float cost = node_pass_cost(v, l, x, y);
        const float via = p.via >= 0 ? node_via_cost(v, l, x, y) : detail::kHeurInf;
        unsigned mask = flags[(l * h + y - ry0) * w + x - rx0];
        if (std::isfinite(cost) && !(cx.no_track_layers & (1u << l))) {
            for (int d = 0; d < 8; ++d) {
                int ux = x + kDx[d], uy = y + kDy[d];
                if (ux >= rx0 && ux <= rx1 && uy >= ry0 && uy <= ry1 &&
                    track_edge_ok(v, d, idx(l, ux, uy), l, x, y, ux, uy)) mask |= 1u << d;
            }
        }
        word(std::bit_cast<uint32_t>(cost)); word(std::bit_cast<uint32_t>(via)); word(mask);
        word(std::bit_cast<uint32_t>(cx.fheur.lookup(l, x, y)));
    }
}
