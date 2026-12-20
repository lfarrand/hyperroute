// SPDX-License-Identifier: AGPL-3.0-or-later
const int fw=rx1-rx0+1, fh=ry1-ry0+1;
const bool record=phase_open_.name=="negotiate 1" && !use_heur && !hard_ && pres_==0 && !count_dom &&
        single && !p.has_neck && cx.clipped && cx.concurrent && static_cast<int64_t>(fw)*fh*nl_<=32768 &&
        forward_nets_.insert(net).second;
std::ofstream snapshot;
auto put=[&](uint32_t v) { snapshot.write(reinterpret_cast<const char*>(&v),4); };
auto local=[&](int n) { return uint32_t((node_l(n)*fh+node_y(n)-ry0)*fw+node_x(n)-rx0); };
uint32_t trace=2166136261u, taken=0;
bool touched=false;
if (record) {
    auto file="forward-"+std::to_string(forward_batch_)+"-"+std::to_string(net)+".bin";
    snapshot.open(file,std::ios::binary);
    put(0x46574431); put(fw); put(fh); put(nl_); put(forward_batch_); put(net);
    put(std::bit_cast<uint32_t>(vc_f)); put(via_steps);
    int max_near=-1;
    for(int d=0;d<=2*via_steps*via_steps;++d) if(std::sqrt(double(d))*g_<p.via_spacing) max_near=d;
    put(static_cast<uint32_t>(max_near));
    for (auto row : bend_tab) for(int d=0;d<8;++d) put(std::bit_cast<uint32_t>(row[d]));
    for(int l=0;l<nl_;++l) for(int d=0;d<8;++d) put(std::bit_cast<uint32_t>(dir_step_[l][d]));
    std::vector<int> starts;
    for(int c:sources) if(cx.nodes[c].seen==cx.search_gen) starts.push_back(c);
    put(static_cast<uint32_t>(starts.size()));
    for(int c:starts) {
        if(cx.nodes[c].g!=0) throw std::runtime_error("unsupported forward source cost");
        put(local(c));
    }
    for(int l=0;l<nl_;++l) for(int y=ry0;y<=ry1;++y) for(int x=rx0;x<=rx1;++x) {
        const auto n=idx(l,x,y);
        if(hist_[n]!=0) throw std::runtime_error("unsupported forward history");
        uint32_t bits=0;
        const bool term_n=(cx.nodes[n].flags&kFlagTerm)!=0;
        if (cx.nodes[n].flags&kFlagGoal) bits|=256;
        if ((!cx.forbid_on || cx.forbid[n]!=cx.forbid_gen) &&
            (term_n || cell_track_ok(static_cell_[n],uint32_t(net)))) bits|=512;
        if (p.via>=0 && !cx.sites[static_cast<size_t>(y)*nx_+x].own && via_check(cx,net,x,y)>=0) bits|=1024;
        for(int d=0;d<8;++d) {
            int xx=x+kDx[d],yy=y+kDy[d];
            if ((cx.no_track_layers&(1u<<l)) || xx<rx0 || xx>rx1 || yy<ry0 || yy>ry1) continue;
            if(cx.corr_on && cx.corr[static_cast<size_t>(yy/cf_)*cnx_+xx/cf_]!=cx.corr_gen) continue;
            int nb=static_cast<int>(idx(l,xx,yy));
            if(cx.forbid_on && cx.forbid[nb]==cx.forbid_gen) continue;
            const bool term_b=(cx.nodes[nb].flags&kFlagTerm)!=0;
            if (!term_b && !cell_track_ok(static_cell_[nb],uint32_t(net))) continue;
            if (term_b || term_n) {
                if(!exact_ok(cx,net,l,center(x,y),center(xx,yy),p.w)) continue;
            } else if ((static_cell_[n]|static_cell_[nb])&kStaticNear) {
                const auto owner=edge_blocker(cx,static_cast<int>(n),d);
                if(owner!=kFree && owner!=net) continue;
            }
            bits|=1u<<d;
        }
        put(bits);put(std::bit_cast<uint32_t>(h(l,x,y)));
    }
}
auto finish_forward = [&](bool found) {
    if(!record) return;
    put(taken); put(trace); put(touched); put(found?static_cast<uint32_t>(path.size()):0);
    if(found) for(int n:path) put(local(n));
    snapshot.flush();
    if(!snapshot) throw std::runtime_error("write forward capture failed");
};
