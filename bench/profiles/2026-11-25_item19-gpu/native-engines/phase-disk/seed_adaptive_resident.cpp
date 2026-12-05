// SPDX-License-Identifier: AGPL-3.0-or-later
// c++ -O2 -std=c++20 -ffp-contract=off seed_adaptive_resident.cpp -o replay
// hipcc -x hip -O2 -std=c++20 -ffp-contract=off --offload-arch=gfx1201 seed_adaptive_resident.cpp -o replay
#if defined(__HIP__)
#include <hip/hip_runtime.h>
#endif
#include "seed_adaptive_resident.hpp"
#include <algorithm>
#include <bit>
#include <chrono>
#include <iomanip>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace resident;
namespace fs=std::filesystem;
static_assert(std::endian::native==std::endian::little);
struct Indexed { U id; Label label; };
struct Flags { U id,flags; };
struct SiteControl { U id,valid,occ,own; };
static_assert(sizeof(Indexed)==20 && sizeof(Flags)==8 && sizeof(SiteControl)==16);

void require(bool ok,const char* why) { if (!ok) throw std::runtime_error(why); }
template<class T> std::vector<T> read(const fs::path& name) {
    auto size=fs::file_size(name);
    require(size%sizeof(T)==0 && size/sizeof(T)<=std::numeric_limits<I>::max(),"invalid file size");
    std::vector<T> out(size/sizeof(T));
    std::ifstream f(name,std::ios::binary);
    f.exceptions(std::ios::badbit|std::ios::failbit);
    if (size) f.read(reinterpret_cast<char*>(out.data()),size);
    return out;
}
template<class T> void write(const fs::path& name,const std::vector<T>& v) {
    std::ofstream f(name,std::ios::binary);
    f.exceptions(std::ios::badbit|std::ios::failbit);
    if (!v.empty()) f.write(reinterpret_cast<const char*>(v.data()),v.size()*sizeof(T));
}
template<class T> void ordered(const std::vector<T>& a) {
    for (size_t i=1;i<a.size();++i) require(a[i-1].id<a[i].id,"unsorted or duplicate id");
}
#if defined(__HIP__)
void check(hipError_t e) { if (e!=hipSuccess) throw std::runtime_error(hipGetErrorString(e)); }
#endif
size_t allocated_bytes=0,uploaded_bytes=0,downloaded_bytes=0;
template<class T> struct Buffer {
    T* p=nullptr;
    size_t n;
    explicit Buffer(size_t count):n(count) {
        allocated_bytes+=n*sizeof(T);
        if (!n) return;
#if defined(__HIP__)
        check(hipMalloc(reinterpret_cast<void**>(&p),n*sizeof(T)));
#else
        p=new T[n];
#endif
    }
    explicit Buffer(const std::vector<T>& data):Buffer(data.size()) { upload(data); }
    void upload(const std::vector<T>& data) {
        require(data.size()<=n,"upload size");
        uploaded_bytes+=data.size()*sizeof(T);
        if (data.empty()) return;
#if defined(__HIP__)
        check(hipMemcpy(p,data.data(),data.size()*sizeof(T),hipMemcpyHostToDevice));
#else
        std::copy(data.begin(),data.end(),p);
#endif
    }
    void zero() {
        if (!n) return;
#if defined(__HIP__)
        check(hipMemset(p,0,n*sizeof(T)));
#else
        std::fill_n(p,n,T{});
#endif
    }
    std::vector<T> take(size_t count) const {
        require(count<=n,"download size");
        downloaded_bytes+=count*sizeof(T);
        std::vector<T> v(count);
        if (!count) return v;
#if defined(__HIP__)
        check(hipMemcpy(v.data(),p,count*sizeof(T),hipMemcpyDeviceToHost));
#else
        std::copy_n(p,count,v.data());
#endif
        return v;
    }
    ~Buffer() {
#if defined(__HIP__)
        if (p) hipFree(p);
#else
        delete[] p;
#endif
    }
    Buffer(const Buffer&)=delete;
    Buffer& operator=(const Buffer&)=delete;
};

using Clock=std::chrono::steady_clock;
auto elapsed_ns(Clock::time_point from,Clock::time_point to) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(to-from).count();
}
int main(int argc,char** argv) try {
    const auto start=Clock::now();
    require(argc>=3 && argc<=5,"replay INPUT NEW_OUTPUT [QUOTA] [--audit]");
    fs::path src=argv[1],out=argv[2];
    unsigned long long q=argc>=4?std::stoull(argv[3]):4096;
    require(q && q<=0xffffffffu,"quota range");
    U quota=U(q);
    bool audit=argc==5;
    require(!audit || std::string(argv[4])=="--audit","unknown option");

    auto mm=read<Meta>(src/"meta");
    require(mm.size()==1,"meta length");
    auto m=mm.front();
    require(m.nx==3445 && m.ny==1181 && m.nl==4 && m.x0==0 && m.y0==0 &&
            m.x1==3444 && m.y1==1180 && m.first==8192 && m.second==131072 &&
            m.via_steps==12 && m.gen!=0,"unsupported checkpoint");
    auto nodes=read<Node>(src/"nodes");
    auto edges=read<Edge>(src/"edges");
    auto sites=read<Site>(src/"sites");
    auto entry=read<Indexed>(src/"labels");
    auto queue=read<K>(src/"queue");
    ordered(nodes); ordered(edges); ordered(sites); ordered(entry);
    require(!nodes.empty() && nodes.size()<=m.nx*m.ny*m.nl && nodes.back().id<m.nx*m.ny*m.nl &&
            (sites.empty() || sites.back().id<m.nx*m.ny),"index range");
    U nn=U(nodes.size()),heap_cap=2*nn,path_cap=4096;
    require(queue.size()<=heap_cap,"entry heap capacity");
    std::vector<Label> labels(nn);
    for (U i=0;i<nn;++i) {
        require(nodes[i].fixed<16,"invalid fixed flags");
        labels[i].flags=B(nodes[i].fixed);
    }
    for (auto v:entry) {
        I i=lookup(nodes.data(),nn,v.id);
        require(i>=0 && v.label.seen==m.gen && v.label.dir<=9 &&
                (v.label.flags&15)==nodes[i].fixed,"invalid initial label");
        labels[i]=v.label;
    }
    for (K k:queue) {
        I i=lookup(nodes.data(),nn,U(k));
        require(i>=0 && labels[i].seen==m.gen,"unknown entry queue node");
    }
    require(fs::create_directory(out),"output already exists");
    // Only activation membership is needed from the entry queue; its physical order is immaterial.
    State init{};
    init.stage=2; init.row=m.first; init.cache_valid=m.cache_valid; init.border=m.border;
    init.heap_size=init.peak=U(queue.size());
    const auto prepared=Clock::now();
    std::string device="host",arch;
#if defined(__HIP__)
    int device_id=0;
    hipDeviceProp_t props{};
    check(hipGetDevice(&device_id));
    check(hipGetDeviceProperties(&props,device_id));
    device=props.name;
    arch=props.gcnArchName;
#endif
    Buffer<Node> dn(nodes);
    Buffer<Edge> de(edges);
    Buffer<Site> ds(sites);
    Buffer<Label> dl(labels);
    Buffer<U> pending(nn), path(path_cap);
    pending.zero();
    Buffer<K> heap(heap_cap);
    heap.upload(queue);
    Buffer<State> state(std::vector<State>{init});
    Input input{m,dn.p,de.p,nn,U(edges.size()),U(sites.size())};
    Work work{dl.p,pending.p,ds.p,heap.p,heap_cap,path.p,path_cap};
    // Diagnostic capacities depend only on the sparse domain. Exhaustion returns Capacity.
    U cap=audit?4*nn:0,scap=audit?heap_cap:0;
    Buffer<Event> raw(cap);
    Buffer<K> accepted(cap),pre1(scap),post1(scap),pre2(scap),post2(scap);
    Buffer<Offer> offers(cap);
    Log log{raw.p,accepted.p,offers.p,{pre1.p,post1.p,pre2.p,post2.p},cap,cap,cap,scap};
#if defined(__HIP__)
    check(hipDeviceSynchronize());
#endif
    const auto ready=Clock::now();
    U status=Running,launches=0;
    while (status==Running) {
#if defined(__HIP__)
        hipLaunchKernelGGL(resident_suffix,dim3(1),dim3(1),0,0,input,work,log,state.p,quota);
        check(hipGetLastError());
        check(hipMemcpy(&status,state.p,sizeof(status),hipMemcpyDeviceToHost));
#else
        Loop{input,work,log,*state.p}.run(quota);
        status=state.p->status;
#endif
        ++launches;
        downloaded_bytes+=sizeof(status);
    }
    const auto complete=Clock::now();
    auto s=state.take(1).front();
    // A non-goal handback discards local mutations. The original host checkpoint is retained.
    std::vector<U> result={s.row,s.border,U(s.status==Goal)};
    if (s.status==Goal) {
        auto chain=path.take(s.path_length);
        result.insert(result.end(),chain.rbegin(),chain.rend());
    }
    const auto returned=Clock::now();
    write(out/"exit",result);
    const auto exit_written=Clock::now();
    auto validation_start=downloaded_bytes;
    if (audit) {
        write(out/"raw",raw.take(s.raw_count));
        write(out/"accepted",accepted.take(s.accepted_count));
        write(out/"offers",offers.take(s.offer_count));
        auto sorted=[&](const char* file,const Buffer<K>& buffer,U count) {
            auto keys=buffer.take(count); std::sort(keys.begin(),keys.end()); write(out/file,keys);
        };
        if (s.status==Goal || s.status==Empty) {
            sorted("pre1",pre1,s.pre[0]); sorted("post1",post1,s.post[0]);
            sorted("pre2",pre2,s.pre[1]); sorted("post2",post2,s.post[1]);
            sorted("exit-queue",heap,s.heap_size);
            auto last=dl.take(nn);
            std::vector<Indexed> live;
            std::vector<Flags> flags;
            for (U i=0;i<nn;++i) {
                if (last[i].seen==m.gen) live.push_back({nodes[i].id,last[i]});
                else if (last[i].flags) flags.push_back({nodes[i].id,last[i].flags});
            }
            write(out/"exit-labels",live); write(out/"exit-flags",flags);
            std::vector<SiteControl> forward;
            for (auto site:ds.take(sites.size())) {
                if (site.valid || site.own) forward.push_back({site.id,site.valid,site.occ,site.own});
            }
            write(out/"forward-sites",forward);
        }
    }
    const auto audited=Clock::now();
    std::ofstream f(out/"state.json");
    f.exceptions(std::ios::badbit|std::ios::failbit);
    f<<"{\n";
    auto member=[&](const char* name,auto value){f<<"  \""<<name<<"\": "<<value<<",\n";};
    member("status",s.status); member("row",s.row); member("stage",s.stage);
    member("phase",s.phase); member("cursor",s.cursor);
    member("bad_node",s.bad_node); member("detail",s.detail); member("peak_keys",s.peak);
    member("raw",s.raw_count); member("accepted",s.accepted_count); member("track_offers",s.tracks);
    member("via_offers",s.vias); member("edge_calls",s.edge_calls); member("via_calls",s.via_calls);
    member("near_checks",s.via_near); member("near_blocks",s.near_blocks);
    member("coarse_accepted",s.stages[0]); member("fine_accepted",s.stages[1]);
    member("goal",s.goal); member("border",s.border); member("path_nodes",s.path_length);
    member("quota",quota); member("dispatches",launches); member("allocated_bytes",allocated_bytes);
    member("initial_buffer_upload_bytes",uploaded_bytes);
    member("dispatch_arg_field_bytes",sizeof(Input)+sizeof(Work)+sizeof(Log)+sizeof(State*)+sizeof(U));
    member("status_poll_bytes",size_t(launches)*sizeof(U)); member("final_state_bytes",sizeof(State));
    member("path_return_bytes",s.path_length*sizeof(U));
    member("audit_readback_bytes",downloaded_bytes-validation_start);
    f<<"  \"exit_queue_keys\": "<<s.heap_size<<"\n}\n";
    f.close();
    const auto recorded=Clock::now();
    std::ofstream clocks(out/"clocks.json");
    clocks.exceptions(std::ios::badbit|std::ios::failbit);
    clocks<<"{\n  \"device\": "<<std::quoted(device)<<",\n  \"gcnArchName\": "<<std::quoted(arch)
          <<",\n  \"input_prepare_ns\": "<<elapsed_ns(start,prepared)
          <<",\n  \"allocate_upload_ready_ns\": "<<elapsed_ns(prepared,ready)
          <<",\n  \"input_through_ready_ns\": "<<elapsed_ns(start,ready)
          <<",\n  \"dispatch_and_polls_ns\": "<<elapsed_ns(ready,complete)
          <<",\n  \"result_return_ns\": "<<elapsed_ns(complete,returned)
          <<",\n  \"exit_write_ns\": "<<elapsed_ns(returned,exit_written)
          <<",\n  \"audit_ns\": "<<elapsed_ns(exit_written,audited)
          <<",\n  \"state_write_ns\": "<<elapsed_ns(audited,recorded)
          <<",\n  \"main_through_results_ns\": "<<elapsed_ns(start,recorded)<<"\n}\n";
    return s.status==Goal || s.status==Empty ? 0 : 2;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n'; return 1;
}
