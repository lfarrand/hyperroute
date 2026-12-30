// SPDX-License-Identifier: AGPL-3.0-or-later
#include "run.hpp"
#include "exact_raster.hpp"

int main(int argc, char** argv) {
    using namespace kr;
    using namespace kr::raster;
    check(argc == 4);
    start(argv[3]);
    std::string scale = argv[1];
    int w = scale=="small" ? 48 : scale=="medium" ? 192 : 384;
    int h = w*2/3, layers = w/48 == 8 ? 12 : w/48;
    Grid grid{w,h,{0,0},1};
    Audit a;
    a.request_metal = std::string(argv[2])=="metal";
    size_t n = w*h;
    double stamp=0, zone=0, label=0, distance=0;
    for (int z=0; z<layers; ++z) {
        auto copper = Shape::capsule({2.,4.+z},{w-3.,h-6.-z},2);
        auto outline = Shape::polygon({{1,1},{w-2.,1},{w-2.,h-2.},{w*0.5,h-6.},{1,h-2.}});
        Mask seeds(n);
        for (int y=2; y<h; y+=19)
            for (int x=2+z; x<w; x+=19) seeds[y*w+x]=1;
        auto t = Timer::now();
        auto s = mask(a,grid,copper,Test::Clearance,2);
        stamp += ms(t);
        t = Timer::now();
        auto ring = mask(a,grid,outline,Test::Ring);
        zone += ms(t);
        t = Timer::now();
        auto surviving = ring;
        for (size_t i=0;i<n;++i) surviving[i] &= !s[i];
        auto ids = islands(a,w,h,surviving);
        label += ms(t);
        t = Timer::now();
        auto d = edt(a,w,h,seeds);
        distance += ms(t);
        write_array(s);
        write_array(ring);
        write_array(ids.ids);
        write_array(ids.sizes);
        write_array(std::array{ids.count,ids.main});
        write_array(d);
    }
    check(a.cpu_cells == (a.request_metal ? 0 : 4*n*layers));
    if (a.request_metal)
        check(a.stamps == n*layers && a.zones == n*layers && a.labels == n*layers && a.distances == n*layers);
    std::cout << "{\"ms\":" << stamp+zone+label+distance << ",\"stamp\":" << stamp
              << ",\"zone\":" << zone << ",\"islands\":" << label << ",\"edt\":" << distance
              << ",\"cells\":" << n*layers*4 << ",\"cpu_cells\":" << a.cpu_cells
              << ",\"device\":" << (a.request_metal ? 2*rounded(n*8) : 0) << "}\n";
}
