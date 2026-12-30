// SPDX-License-Identifier: AGPL-3.0-or-later
#include "run.hpp"
#ifdef MATERIAL
#include "tests/test_phase_cz_cx_fdtd_materials_keymaps.cpp"
#else
#include "tests/test_fdtd_accel.cpp"
#endif

int main(int argc, char** argv) {
    check(argc == 4);
    start(argv[3]);
    std::string name = argv[1], arm = argv[2];
    auto mode = arm == "scalar" ? FdtdBackend::reference :
                arm == "neon" ? FdtdBackend::planes : FdtdBackend::metal;
#ifdef MATERIAL
    auto select = [&](auto m) {
        m.backend = mode;
        if (name == "copper") m.regions.clear();
        if (name == "magnetic" || name == "dielectric") {
            m.surfaces.clear();
            auto& region = m.regions.front();
            if (name == "magnetic") region.electric.reset();
            else {
                region.magnetic = {};
                region.magnetic_conductivity = 0;
            }
        }
        return m;
    };
    auto grid = line(5, 500, 400, 3, 2);
    grid.x[2] = 950;
    auto req = duration(100);
    req.cpml[0] = 1;
    req.magnetic_symmetry[0] = false;
    req.initial = {{{2,1,0,FdtdSite::Ez},1}, {{3,1,1,FdtdSite::Hx},0.002}};
    req.probes = {{3,2,1,FdtdSite::Hy}, {3,1,1,FdtdSite::Ex}};
    auto mat = select(scene(5,3,2)), pm = select(scene(2,1,1));
    auto port_mesh = line(2,450,500);
    FdtdMaterialBudget budget;
    auto t = Timer::now();
    auto field = solve_fdtd_materials(grid, req, mat);
    double field_ms = ms(t);
    auto port = solve_fdtd_material_port(port_mesh, duration(2400), gap(), pm, &budget);
    double total = ms(t);
    check(field.run.complete && port.converged && port.bins.size() == 3);
    auto& b = field.budget;
    if (arm == "metal") check(b.metal_steps == 100 && budget.metal_steps == 2400);
    if (arm == "neon") check(b.vector_pairs > 0);
    write_array(bytes(field.run));
    for (auto& bin : port.bins) {
        check(bin.s11 && std::abs(*bin.s11) <= 1);
        write_array(std::array{bin.s11->real(), bin.s11->imag()});
    }
    std::cout << "{\"ms\":" << total << ",\"field_ms\":" << field_ms
              << ",\"metal_steps\":" << b.metal_steps + budget.metal_steps
              << ",\"pairs\":" << b.vector_pairs + budget.vector_pairs
              << ",\"conductor_J\":" << b.conductor_j << ",\"magnetic_J\":" << b.magnetic_j
              << ",\"dielectric_J\":" << b.dielectric_j << "}\n";
#else
    auto opt = options(mode);
    FdtdProfile p;
    double total;
    if (name == "port") {
        auto m = gap();
        m.x.clear();
        m.copper.clear();
        for (int i=0; i<=24; ++i) m.x.push_back(250.*i);
        for (size_t i=0; i<24; ++i) {
            m.copper.push_back({i,0,0,0,false});
            m.copper.push_back({i,0,1,1,false});
        }
        auto port = feed();
        port.plane = 12;
        port.band.low_hz *= 40;
        port.band.high_hz *= 40;
        for (auto& f : port.frequencies_hz) f *= 40;
        FdtdRequest req;
        req.magnetic_symmetry = {false,true,false};
        req.cpml[0] = 6;
        req.steps = req.step_limit = 800;
        auto t = Timer::now();
        auto r = run_fdtd_port(m,req,port,opt,p);
        total = ms(t);
        check(r && r->converged && r->bins.size()==3);
        auto changed = port;
        changed.load = {75};
        FdtdProfile tmp;
        check(bool(run_fdtd_port(m,req,changed,opt,tmp)));
        auto repeat = run_fdtd_port(m,req,port,opt,tmp);
        check(repeat && repeat->converged);
        for (size_t i=0; i<3; ++i) {
            auto& s = r->bins[i].s11;
            auto& d = repeat->bins[i].s11;
            check(s && d && !std::memcmp(&*s,&*d,sizeof(*s)));
            write_array(std::array{s->real(),s->imag()});
        }
    } else {
        auto m = fixture(name=="coupon" ? 9 : name=="dense" ? 25 : 129);
        if (name=="large") {
            while (m.y.size()<129) m.y.push_back(m.y.size()*120.);
            while (m.z.size()<65) m.z.push_back(m.z.size()*(80.+m.z.size()));
        }
        auto req = pulse();
        auto t = Timer::now();
        auto r = run_fdtd(m,req,opt,p);
        total = ms(t);
        check(r && r->complete && r->steps==16);
        if (arm=="neon") check(p.vector_pairs>0);
        auto changed = req;
        changed.initial[0].value = -0.75;
        FdtdProfile tmp;
        auto dirty = run_fdtd(m,changed,opt,tmp);
        check(dirty && dirty->fields!=r->fields);
        dirty.reset();
        auto repeat = run_fdtd(m,req,opt,tmp);
        check(repeat && repeat->complete && repeat->steps==16 && r->traces==repeat->traces);
        check(!std::memcmp(r->fields.data(),repeat->fields.data(),r->fields.size()*sizeof(r->fields[0])));
        write_array(r->fields);
        for (auto& trace : r->traces) write_array(trace);
    }
    check(p.refusals.empty() && p.backend==mode);
    std::cout << "{\"ms\":" << total << ",\"pairs\":" << p.vector_pairs
              << ",\"host\":" << p.peak_host << ",\"device\":" << p.peak_device
              << ",\"uploaded\":" << p.uploaded << ",\"downloaded\":" << p.downloaded
              << ",\"dirty_diff\":0,\"setup_s\":" << p.setup_s << ",\"transfer_s\":" << p.transfer_s
              << ",\"update_s\":" << p.update_s << "}\n";
#endif
}
