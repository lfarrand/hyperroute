// SPDX-License-Identifier: AGPL-3.0-or-later
// Direct global addresses in the bounded two-build Metal diagnostic.
#pragma once
#include <array>

namespace backward_patch {
struct RegionPlane {
    id<MTLBuffer> buffer=nil, valid=nil;
    std::vector<unsigned char> loaded;
    int pitch=0,height=0,layers=0;

    void allocate(id<MTLDevice> device,int w,int h,int depth,std::size_t stride,bool needs_directory) {
        pitch=w; height=h; layers=depth;
        std::size_t plane=std::size_t(w)*h;
        buffer=[device newBufferWithLength:plane*depth*stride options:MTLResourceStorageModeShared];
        if (!buffer) throw std::bad_alloc();
        loaded.assign(plane,0);
        if (needs_directory) {
            valid=[device newBufferWithLength:plane options:MTLResourceStorageModeShared];
            if (!valid) throw std::bad_alloc();
            // Count this cold initialization separately from first-use record stores.
            std::memset(valid.contents,0,plane);
        }
    }

    template<class T>
    std::size_t load(int x,int y,int w,int h,const std::vector<T>& values) {
        if (x<0 || y<0 || x+w>pitch || y+h>height || values.size()!=std::size_t(w)*h*layers)
            throw std::runtime_error("spatial refill outside plane");
        auto out=static_cast<unsigned char*>(buffer.contents);
        auto flags=valid ? static_cast<unsigned char*>(valid.contents) : nullptr;
        std::size_t bytes=0;
        for (int row=0;row<h;++row) for (int col=0;col<w;++col) {
            auto at=std::size_t(y+row)*pitch+x+col;
            if (loaded[at]) continue;
            loaded[at]=1;
            for (int l=0;l<layers;++l) {
                auto index=at+std::size_t(l)*pitch*height;
                std::memcpy(out+index*sizeof(T),&values[(l*h+row)*w+col],sizeof(T));
                bytes+=sizeof(T);
            }
            if (flags) { flags[at]=1; ++bytes; }
        }
        return bytes;
    }
};
}
