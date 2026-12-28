// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include <cstdio>
int main(){@autoreleasepool{id<MTLDevice> d=MTLCreateSystemDefaultDevice();
printf("%s unified=%d maxBuffer=%llu rt=%d\n",d.name.UTF8String,d.hasUnifiedMemory,(unsigned long long)d.maxBufferLength,d.supportsRaytracing);
for(int f=1007;f<=1011;f++)printf("family %d %d\n",f,[d supportsFamily:(MTLGPUFamily)f]);
struct T{const char*n;const char*s;};T t[]={
{"ulong arithmetic","kernel void k(device ulong* a [[buffer(0)]]){a[0]=a[0]*3ul+(1ul<<40);}"},
{"ulong atomic max (void)","kernel void k(device atomic_ulong* a [[buffer(0)]]){atomic_max_explicit(a,1ul<<40,memory_order_relaxed);}"},
{"ulong atomic fetch_add","kernel void k(device atomic_ulong* a [[buffer(0)]]){atomic_fetch_add_explicit(a,1ul,memory_order_relaxed);}"},
{"ulong atomic compare_exchange","kernel void k(device atomic_ulong* a [[buffer(0)]]){ulong e=0;atomic_compare_exchange_weak_explicit(a,&e,1ul,memory_order_relaxed,memory_order_relaxed);}"},
{"double","kernel void k(device float* a [[buffer(0)]]){double x=a[0];a[0]=float(x*2);}"}};
for(auto&x:t){NSError*e=nil;NSString*src=[NSString stringWithFormat:@"#include <metal_stdlib>\nusing namespace metal;\n%s",x.s];
id<MTLLibrary> l=[d newLibraryWithSource:src options:nil error:&e];if(!l){printf("%s: does not compile\n",x.n);continue;}
id<MTLComputePipelineState> p=[d newComputePipelineStateWithFunction:[l newFunctionWithName:@"k"] error:&e];if(!p){printf("%s: no pipeline\n",x.n);continue;}
id<MTLBuffer> b=[d newBufferWithLength:8 options:MTLResourceStorageModeShared];*(unsigned long long*)b.contents=7;
id<MTLCommandBuffer> c=[[d newCommandQueue] commandBuffer];auto q=[c computeCommandEncoder];[q setComputePipelineState:p];[q setBuffer:b offset:0 atIndex:0];[q dispatchThreads:MTLSizeMake(1,1,1) threadsPerThreadgroup:MTLSizeMake(1,1,1)];[q endEncoding];[c commit];[c waitUntilCompleted];
printf("%s: runs, status %ld, value %llu\n",x.n,(long)c.status,*(unsigned long long*)b.contents);}}}
