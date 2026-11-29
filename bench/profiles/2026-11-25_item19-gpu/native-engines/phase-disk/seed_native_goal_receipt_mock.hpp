// SPDX-License-Identifier: AGPL-3.0-or-later
// CPU stand-ins for explicitly synchronous, ordered execution in the test.
// No timing or device behavior is inferred from these calls.
#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <vector>
#include <cstring>
#include <cstdlib>
#include <new>
using uint = unsigned;
using std::min;
using std::max;
using std::isfinite;
#define __device__
#define __global__
struct { unsigned x; } blockIdx{}, threadIdx{};
struct uint2 { unsigned x,y; };
inline uint2 make_uint2(unsigned x,unsigned y){return {x,y};}
inline unsigned __float_as_uint(float x){return std::bit_cast<unsigned>(x);}
inline float __uint_as_float(unsigned x){return std::bit_cast<float>(x);}
inline double __longlong_as_double(unsigned long long x){return std::bit_cast<double>(x);}
inline unsigned __popc(unsigned x){return std::popcount(x);}

using hipError_t = int;
using hipEvent_t = int*;
enum {hipSuccess, hipMemcpyHostToDevice,hipMemcpyDeviceToHost,hipMemcpyDeviceToDevice};
inline std::vector<size_t> downloads;
inline const char* hipGetErrorString(int){return "mock error";}
inline int hipGetDevice(int* i){*i=0; return 0;}
struct hipDeviceProp_t {const char* name; const char* gcnArchName;};
inline int hipGetDeviceProperties(hipDeviceProp_t* d,int){*d={"AMD Radeon RX 9070 XT","gfx1201"}; return 0;}
inline int hipEventCreate(hipEvent_t* e){*e=new int{}; return 0;}
inline int hipEventDestroy(hipEvent_t e){delete e; return 0;}
inline int hipEventRecord(hipEvent_t,void*){return 0;}
inline int hipEventElapsedTime(float* ms,hipEvent_t,hipEvent_t){*ms=0; return 0;}
inline int hipGetLastError(){return 0;}
inline int hipMalloc(unsigned** p,size_t n){
    *p=static_cast<unsigned*>(std::malloc(n));
    if (!*p) return 1;
    std::memset(*p,0xbc,n);
    return 0;
}
inline int hipFree(unsigned* p){std::free(p); return 0;}
inline int hipMemcpy(unsigned* dst,const unsigned* src,size_t bytes,int direction){
    if (direction==hipMemcpyDeviceToHost) downloads.push_back(bytes);
    std::memcpy(dst,src,bytes);
    return 0;
}
inline int hipMemcpyAsync(unsigned* dst,const unsigned* src,size_t bytes,int direction){
    return hipMemcpy(dst,src,bytes,direction);
}
template<class F, class... Args>
void launch(F kernel,uint groups,uint threads,Args... args){
    for (blockIdx.x=0;blockIdx.x<groups;++blockIdx.x)
        for (threadIdx.x=0;threadIdx.x<threads;++threadIdx.x) kernel(args...);
}
