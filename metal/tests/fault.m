// One deliberate bad access, to check that the kext fails only this program and gets the chip running again
// (2026-12-31). "good" is the control and the check afterwards; run it in a new process after "write" or "read".
#import <Metal/Metal.h>
#import <Foundation/Foundation.h>
#include <stdio.h>
#include <string.h>

static id<MTLCommandBuffer> run(id<MTLCommandQueue> q, id<MTLComputePipelineState> p, id<MTLBuffer> b) {
    id<MTLCommandBuffer> c = [q commandBuffer];
    id<MTLComputeCommandEncoder> e = [c computeCommandEncoder];
    [e setComputePipelineState:p];
    [e setBuffer:b offset:0 atIndex:0];
    [e dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
    [e endEncoding];
    [c commit];
    [c waitUntilCompleted];
    printf("status %ld %s\n", (long)c.status, c.error ? c.error.localizedDescription.UTF8String : "no error");
    fflush(stdout);
    return c;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        const char *mode = argc > 1 ? argv[1] : "good";
        if (strcmp(mode, "good") && strcmp(mode, "write") && strcmp(mode, "read")) {
            puts("usage: tvk-metal-fault good|write|read");
            return 2;
        }
        NSError *err = nil;
        id<MTLDevice> d = MTLCreateSystemDefaultDevice();
        id<MTLLibrary> lib = [d newLibraryWithURL:[NSURL fileURLWithPath:@"metal/tests/fault.air"] error:&err];
        id<MTLCommandQueue> q = [d newCommandQueue];
        id<MTLBuffer> b = [d newBufferWithLength:4096 options:0];
        id<MTLComputePipelineState> good =
            [d newComputePipelineStateWithFunction:[lib newFunctionWithName:@"good_k"] error:&err];
        id<MTLComputePipelineState> chosen = strcmp(mode, "good") ? [d newComputePipelineStateWithFunction:
            [lib newFunctionWithName:[NSString stringWithFormat:@"%s_k", mode]] error:&err] : good;
        if (!q || !b || !good || !chosen) {
            printf("FAILED setup: %s\n", err ? err.localizedDescription.UTF8String : "no device or object");
            return 1;
        }
        uint32_t *out = b.contents;
        out[0] = 0;
        printf("device %s, control\n", d.name.UTF8String);
        if (run(q, good, b).status != MTLCommandBufferStatusCompleted || out[0] != 13) {
            puts("FAILED the control dispatch");
            return 1;
        }
        if (!strcmp(mode, "good")) {
            puts("PASSED");
            return 0;
        }
        printf("one bad %s\n", mode);
        fflush(stdout);
        int reported = run(q, chosen, b).status == MTLCommandBufferStatusError;
        puts("after it, same program");
        run(q, good, b);
        puts(reported ? "PASSED the bad dispatch was reported as an error" : "FAILED no error reported");
        return reported ? 0 : 1;
    }
}
