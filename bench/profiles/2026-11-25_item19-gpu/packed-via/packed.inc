// SPDX-License-Identifier: AGPL-3.0-or-later
auto packed_scan = [&](bool gpu) {
    const int cols=(nx_+31)/32, pad=(vc.r+31)/32+1, stride=cols+2*pad;
    const size_t taps=static_cast<size_t>(ny_)*stride;
    std::vector<uint32_t> input(taps+2*vc.disk.size());
    for(int y=0;y<ny_;++y) {
        const auto row=free2d.data()+static_cast<size_t>(y)*nx_;
        for(int col=0;col<cols;++col) {
            uint32_t bits=0;
            int len=std::min(32,nx_-32*col);
            for(int b=0;b<len;++b) bits |= uint32_t(row[32*col+b]!=0)<<b;
            input[static_cast<size_t>(y)*stride+pad+col]=bits;
        }
    }
    for(size_t k=0;k<vc.disk.size();++k) {
        auto o=vc.disk[k];
        const int q=o.dx>=0 ? o.dx/32 : -((-o.dx+31)/32);
        input[taps+2*k]=static_cast<uint32_t>(o.dy*stride+q);
        input[taps+2*k+1]=static_cast<uint32_t>(o.dx-32*q);
    }
    std::vector<uint32_t> out(static_cast<size_t>(ny_)*cols);
    if (gpu) {
        via_probe::device(shader,false).get()->packed(cols,ny_,vc.r,pad,vc.disk.size(),input,out);
    } else {
        for(int y=vc.r;y<ny_-vc.r;++y) {
            for(int col=0;col<cols;++col) {
                uint32_t center=static_cast<uint32_t>(y*stride+col+pad), available=UINT32_MAX;
                for(size_t k=0;k<vc.disk.size() && available;++k) {
                    const uint32_t i=center+input[taps+2*k], shift=input[taps+2*k+1];
                    uint32_t aligned=input[i]>>shift;
                    if(shift) aligned |= input[i+1]<<(32-shift);
                    available &= aligned;
                }
                out[static_cast<size_t>(y)*cols+col]=available;
            }
        }
    }
    for(int y=vc.r;y<ny_-vc.r;++y) {
        size_t row=static_cast<size_t>(y)*nx_;
        for(int x=vc.r;x<nx_-vc.r;++x) {
            const size_t cell=row+x;
            if ((out[static_cast<size_t>(y)*cols+x/32] & (1u<<(x%32))) && !no_via_[cell] &&
                vc.sites[cell]==ViaClass::Site::CheckStatic) vc.sites[cell]=ViaClass::Site::Free;
        }
    }
    for (auto [cell,owner] : vc.mask_owners)
        if (vc.sites[cell]==ViaClass::Site::Free) vc.sites[cell]=ViaClass::Site::CheckStatic;
};
