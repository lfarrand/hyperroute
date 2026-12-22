// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "resident.hpp"
#include <array>
#include <cstdlib>
#include <memory>
#include <string_view>

namespace dyn_via {
constexpr int side=16, cells=side*side;
struct Tile {
    long long version=-1;
    std::array<uint64_t,4> known{};
    bool queued=false;
};
struct Field {
    std::vector<Tile> tiles;
    std::vector<uint16_t> values;
    std::vector<int> pending;
    unsigned misses_since_flush=0;
};
struct Revisions {
    std::vector<long long> input,output;
};
struct Entry {
    Field* field;
    int tile,cell;
    bool hot;
    uint16_t value;
};

class Cache {
    int width,height,cols,rows,reach;
    bool batch, use_gpu, persistent, asynchronous;
    std::unique_ptr<PersistentKernel> persistent_kernel;
    std::unique_ptr<ResidentMaps> resident;
    struct Submission {
        Field* field{};
        bool hard{};
        std::vector<int> ids;
        std::vector<long long> versions;
    } in_flight;
    const char* shader;
    std::array<Revisions,2> versions;
    std::vector<Field> fields;
    std::unique_ptr<via_probe::Kernel> kernel;
public:
    uint64_t queries=0,hits=0,flushes=0,tiles_filled=0,discarded=0;
    uint64_t halo_words_written=0;
    uint64_t input_words() const { return resident ? resident->words_written : halo_words_written; }
    bool verify;
    Cache(int w,int h,int classes,int max_radius,const char* mode)
        : width(w),height(h),cols((w+side-1)/side),rows((h+side-1)/side),
          reach((max_radius+side-1)/side),batch(std::string_view(mode)!="memo"),
          use_gpu(std::string_view(mode)=="resident" || std::string_view(mode)=="gpu" || std::string_view(mode)=="persistent" || std::string_view(mode)=="async"),
          persistent(std::string_view(mode)=="resident" || std::string_view(mode)=="persistent" || std::string_view(mode)=="async"),
          asynchronous(std::string_view(mode)=="async"),shader(std::getenv("HR_DYNAMIC_SHADER")),
          fields(2*classes),verify(std::getenv("HR_DYNAMIC_VERIFY")!=nullptr) {
        if (std::string_view(mode)=="resident") resident=std::make_unique<ResidentMaps>(w,h,max_radius);
        if(use_gpu && !shader)throw std::runtime_error("dynamic via GPU needs a shader");
        if(!use_gpu && std::string_view(mode)!="memo" && std::string_view(mode)!="cpu-tiles")
            throw std::runtime_error("unknown dynamic via mode");
        for(auto& plane:versions) {
            plane.input.assign(cols*rows,-1);
            plane.output.assign(cols*rows,0);
        }
    }
    void changed(int x,int y,int hard,long long version) {
        auto& plane=versions[hard];
        int tx=x/side,ty=y/side,t=ty*cols+tx;
        if(plane.input[t]==version)return;
        plane.input[t]=version;
        for(int yy=std::max(0,ty-reach);yy<=std::min(rows-1,ty+reach);++yy)
            for(int xx=std::max(0,tx-reach);xx<=std::min(cols-1,tx+reach);++xx)
                plane.output[yy*cols+xx]=version;
    }
    template<class Offsets>
    Entry lookup(int cls,bool hard,int x,int y,int radius,const Offsets& disk,const uint16_t* map) {
        ++queries;
        if (asynchronous && in_flight.field && queries % 256 == 0 && persistent_kernel->ready())
            finish();
        Field& f=fields[2*cls+int(hard)];
        if(f.tiles.empty()) { f.tiles.resize(cols*rows);f.values.resize(static_cast<size_t>(cols)*rows*cells); }
        const int id=(y/side)*cols+x/side, cell=(y%side)*side+x%side;
        Tile& t=f.tiles[id];
        const auto& rev=versions[hard].output;
        if(t.version!=rev[id]) { t.known.fill(0);t.version=rev[id]; }
        const auto bit=uint64_t{1}<<(cell%64);
        if(!(t.known[cell/64]&bit) && batch) {
            if(!t.queued && f.pending.size()<96){f.pending.push_back(id);t.queued=true;}
            ++f.misses_since_flush;
            if(!in_flight.field && (f.pending.size()>=96 || f.misses_since_flush>=4096)) {
                flush(f,hard,radius,disk,map,rev);
                f.misses_since_flush=0;
            }
        }
        const bool hot=(t.known[cell/64]&bit)!=0;
        hits+=hot;
        return {&f,id,cell,hot,hot?f.values[static_cast<size_t>(id)*cells+cell]:uint16_t{0}};
    }
    void remember(const Entry& e,uint16_t value) {
        auto& t=e.field->tiles[e.tile];
        t.known[e.cell/64]|=uint64_t{1}<<(e.cell%64);
        e.field->values[static_cast<size_t>(e.tile)*cells+e.cell]=value;
    }
    void finish() {
        if (!in_flight.field) return;
        const auto* results = persistent_kernel->collect();
        auto& field = *in_flight.field;
        const auto& current = versions[in_flight.hard].output;
        for (size_t k = 0; k < in_flight.ids.size(); ++k) {
            int id = in_flight.ids[k];
            if (in_flight.versions[k] == current[id])
                publish(field, id, current[id], results + k*cells);
            else
                ++discarded;
        }
        in_flight.field = nullptr;
        in_flight.ids.clear();
        in_flight.versions.clear();
    }
private:
    static void publish(Field& field, int id, long long version, const uint32_t* output) {
        auto& t = field.tiles[id];
        t.known.fill(UINT64_MAX);
        t.version = version;
        std::copy_n(output, cells, field.values.begin() + static_cast<size_t>(id)*cells);
    }
    void track_submission(Field& field, bool hard, const std::vector<long long>& rev) {
        in_flight.field = &field;
        in_flight.hard = hard;
        in_flight.ids.swap(field.pending);
        for (int id : in_flight.ids) {
            field.tiles[id].queued = false;
            in_flight.versions.push_back(rev[id]);
        }
        if (!asynchronous) finish();
    }
    template<class Offsets>
    void flush(Field& field,bool hard,int r,const Offsets& disk,const uint16_t* map,const std::vector<long long>& rev) {
        ++flushes;tiles_filled+=field.pending.size();
        if (resident) {
            if (!persistent_kernel) persistent_kernel = std::make_unique<PersistentKernel>(shader);
            resident->submit(*persistent_kernel,hard,r,disk,field.pending,versions[hard].input,map);
            track_submission(field,hard,rev);
            return;
        }
        const int halo=side+2*r;
        const size_t offsets=field.pending.size()*static_cast<size_t>(halo)*halo;
        std::vector<uint32_t> input(offsets+disk.size());
        for(size_t k=0;k<disk.size();++k)input[offsets+k]=static_cast<uint32_t>(disk[k].dy*halo+disk[k].dx);
        for(size_t k=0;k<field.pending.size();++k) {
            int id=field.pending[k],x0=(id%cols)*side-r,y0=(id/cols)*side-r;
            const int xmin=std::max(0,x0),xmax=std::min(width,x0+halo);
            for(int y=std::max(0,y0);y<std::min(height,y0+halo);++y) {
                auto* dst=&input[(k*halo+(y-y0))*halo+(xmin-x0)];
                auto* src=map+static_cast<size_t>(y)*width+xmin;
                for(int x=xmin;x<xmax;++x) {
                    const uint32_t count=*src++;
                    *dst++=hard ? uint32_t(count!=0) : count;
                }
            }
        }
        if (use_gpu) halo_words_written += input.size();
        if (persistent) {
            if (!persistent_kernel) persistent_kernel = std::make_unique<PersistentKernel>(shader);
            via_probe::Shape shape{side, static_cast<uint32_t>(r), static_cast<uint32_t>(halo),
                                  static_cast<uint32_t>(field.pending.size()), static_cast<uint32_t>(disk.size()), 0};
            persistent_kernel->submit(shape, input, field.pending.size()*cells);
            track_submission(field,hard,rev);
            return;
        }
        std::vector<uint32_t> out(field.pending.size()*cells);
        if(use_gpu) {
            if(!kernel)kernel=std::make_unique<via_probe::Kernel>(shader);
            kernel->words(side,r,halo,static_cast<uint32_t>(field.pending.size()),
                           static_cast<uint32_t>(disk.size()),input,out);
        } else {
            for(size_t k=0;k<field.pending.size();++k)
                for(int y=0;y<side;++y) for(int x=0;x<side;++x) {
                    uint32_t center=static_cast<uint32_t>((k*halo+r+y)*halo+r+x),v=0;
                    for(size_t o=0;o<disk.size();++o)v=std::max(v,input[center+input[offsets+o]]);
                    out[k*cells+y*side+x]=v;
                }
        }
        for(size_t k=0;k<field.pending.size();++k) {
            int id=field.pending[k];
            field.tiles[id].queued=false;
            publish(field,id,rev[id],out.data()+k*cells);
        }
        field.pending.clear();
    }
};
} // namespace dyn_via
