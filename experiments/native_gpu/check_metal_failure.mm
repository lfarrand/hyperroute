// SPDX-License-Identifier: AGPL-3.0-or-later
#import "metal.mm"

// A queue can hand back a command buffer and then fail to create its encoder.
@interface MissingEncoder : NSObject
@property(nonatomic) BOOL waited;
@end
@implementation MissingEncoder
- (id)commandBuffer { return self; }
- (id)computeCommandEncoder { return nil; }
- (void)waitUntilCompleted { self.waited = YES; }
@end

int main() {
    @autoreleasepool {
        MissingEncoder* queue = [MissingEncoder new];
        {
            Metal driver;
            driver.queue = (id<MTLCommandQueue>)queue;
            if (driver.submit(1, 1.0f)) return 1;
        }
        return queue.waited ? 1 : 0;
    }
}
