// SPDX-License-Identifier: AGPL-3.0-or-later
#import <Metal/Metal.h>
#include <pthread/qos.h>
#include <cstdio>
#include <cstdlib>

#ifdef INJECT
__attribute__((constructor)) static void interactive() {
    if (pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) ||
        qos_class_self() != QOS_CLASS_USER_INTERACTIVE) std::abort();
    std::fputs("interactive\n", stderr);
}
#else
int main() {
    @autoreleasepool {
        auto d = MTLCreateSystemDefaultDevice();
        if (!d) return 1;
        auto t = d.maxThreadsPerThreadgroup;
        std::printf("{\"gpu\":\"%s\",\"unified\":%d,\"max_threads\":[%zu,%zu,%zu],"
                    "\"max_buffer\":%zu,\"recommended_working_set\":%zu,\"thermal\":%ld}\n",
                    d.name.UTF8String, d.hasUnifiedMemory, t.width, t.height, t.depth,
                    d.maxBufferLength, (size_t)d.recommendedMaxWorkingSetSize,
                    (long)NSProcessInfo.processInfo.thermalState);
    }
}
#endif
