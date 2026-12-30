// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// Monterey compatibility layer. Selector contracts adapted from
// NullMoth Systems (2026), NVMTLDevice[_contract], NVMTLObjects, NVMTLGL
// and NVMTLForward. SPDX-License-Identifier: GPL-3.0-only
// Keep this in the bundle so the separately licensed layer stays independent.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <IOSurface/IOSurfaceRef.h>
#import <objc/runtime.h>
#import <os/log.h>

static void missing(id receiver, SEL sel) {
    static NSMutableSet *seen;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ seen = [NSMutableSet new]; });
    const char *name = object_getClassName(receiver);
    NSString *key = [NSString stringWithFormat:@"%s/%s", name, sel_getName(sel)];
    @synchronized (seen) {
        if ([seen containsObject:key]) return;
        [seen addObject:key];
    }
    os_log(OS_LOG_DEFAULT, "TVKAccelMetal missing class=%{public}s selector=%{public}s",
           name, sel_getName(sel));
}

static const char *protocolTypes(Protocol *p, SEL sel) {
    const char *types = protocol_getMethodDescription(p, sel, YES, YES).types;
    if (!types) types = protocol_getMethodDescription(p, sel, NO, YES).types;
    if (types) return types;
    unsigned n = 0;
    Protocol *__unsafe_unretained *parents = protocol_copyProtocolList(p, &n);
    for (unsigned i = 0; i < n && !types; ++i) types = protocolTypes(parents[i], sel);
    free(parents);
    return types;
}

// TVObject's original lookup marks a command failed on a mere signature query.
// Look up real implementations and adopted protocols before assuming a word.
NSMethodSignature *TVKSignature(id receiver, SEL sel) {
    if (!sel) return nil;
    Class cls = object_getClass(receiver);
    Method m = class_getInstanceMethod(cls, sel);
    const char *types = m ? method_getTypeEncoding(m) : NULL;
    for (Class c = cls; c && !types; c = class_getSuperclass(c)) {
        unsigned n = 0;
        Protocol *__unsafe_unretained *list = class_copyProtocolList(c, &n);
        for (unsigned i = 0; i < n && !types; ++i) types = protocolTypes(list[i], sel);
        free(list);
    }
    if (types) return [NSMethodSignature signatureWithObjCTypes:types];
    // Unknown pointers must never be retained as Objective-C objects.
    NSMutableString *guess = [NSMutableString stringWithString:@"Q@:"];
    for (const char *p = sel_getName(sel); *p; ++p)
        if (*p == ':') [guess appendString:@"Q"];
    return [NSMethodSignature signatureWithObjCTypes:guess.UTF8String];
}

void TVKZeroInvocation(id receiver, NSInvocation *call) {
    missing(receiver, call.selector);
    NSUInteger size = call.methodSignature.methodReturnLength;
    if (size) {
        void *zero = calloc(1, size);
        if (zero) [call setReturnValue:zero];
        free(zero);
    }
}

static NSMethodSignature *signature(id obj, SEL cmd, SEL sel) {
    return TVKSignature(obj, sel);
}
static void forward(id obj, SEL cmd, NSInvocation *call) {
    TVKZeroInvocation(obj, call);
}

static NSError *unavailable(id obj, SEL sel) {
    missing(obj, sel);
    return [NSError errorWithDomain:@"org.thea.TVKMetal" code:1
        userInfo:@{NSLocalizedDescriptionKey: NSStringFromSelector(sel)}];
}

// Do not submit a frame whose explicit ordering or drawing commands were lost.
@protocol TVKRecording
- (void)unsupported:(NSString *)reason;
@end
static void reject(id obj, SEL sel) {
    missing(obj, sel);
    [(id<TVKRecording>)obj unsupported:NSStringFromSelector(sel)];
}

// The compiler supplies exact argument and return encodings for each donor.
// No donor is instantiated. Its self at dispatch is the actual layer object.
// Metadata available only on the layer classes. Check the ivar before access.
static id encoderOwner(id obj) {
    Ivar iv = class_getInstanceVariable(object_getClass(obj), "cmd");
    return iv && ivar_getTypeEncoding(iv)[0] == '@' ? object_getIvar(obj, iv) : nil;
}

static MTLTextureSwizzleChannels identity(void) {
    return MTLTextureSwizzleChannelsMake(MTLTextureSwizzleRed, MTLTextureSwizzleGreen,
                                        MTLTextureSwizzleBlue, MTLTextureSwizzleAlpha);
}

static id<MTLFunction> lookup(id library, NSString *name, NSError **error, SEL sel) {
    id fn = name ? [(id<MTLLibrary>)library newFunctionWithName:name] : nil;
    if (!fn && error) *error = unavailable(library, sel);
    return fn;
}

@interface AnswersTVKAccelDevice : NSObject @end
@implementation AnswersTVKAccelDevice
- (MTLAccelerationStructureSizes)accelerationStructureSizesWithDescriptor:(MTLAccelerationStructureDescriptor *)desc { return (MTLAccelerationStructureSizes){0}; }
- (BOOL)areBarycentricCoordsSupported { return NO; }
- (MTLArgumentBuffersTier)argumentBuffersSupport { return 0; }
- (NSMutableDictionary *)copyIOSurfaceSharedTextureProperties:(MTLTextureDescriptor *)d {
    if (!d || d.textureType != MTLTextureType2D || d.storageMode != MTLStorageModeShared ||
        !d.width || !d.height || d.width > 8192 || d.height > 8192 ||
        d.depth != 1 || d.arrayLength != 1 || d.sampleCount != 1 || d.mipmapLevelCount != 1 ||
        (d.usage & ~(MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget | MTLTextureUsagePixelFormatView)))
        return nil;
    uint32_t code;
    switch (d.pixelFormat) {
        case MTLPixelFormatBGRA8Unorm: case MTLPixelFormatBGRA8Unorm_sRGB: code = 'BGRA'; break;
        case MTLPixelFormatRGBA8Unorm: case MTLPixelFormatRGBA8Unorm_sRGB: code = 'RGBA'; break;
        default: return nil;
    }
    size_t row = IOSurfaceAlignProperty(kIOSurfaceBytesPerRow, d.width * 4);
    size_t size = IOSurfaceAlignProperty(kIOSurfaceAllocSize, row * d.height);
    return [@{(__bridge NSString *)kIOSurfaceWidth: @(d.width),
              (__bridge NSString *)kIOSurfaceHeight: @(d.height),
              (__bridge NSString *)kIOSurfacePixelFormat: @(code),
              (__bridge NSString *)kIOSurfaceBytesPerElement: @4,
              (__bridge NSString *)kIOSurfaceBytesPerRow: @(row),
              (__bridge NSString *)kIOSurfaceAllocSize: @(size)} mutableCopy];
}
- (NSArray *)counterSets { return @[]; }
- (NSUInteger)currentAllocatedSize { return 0; }
- (uint64_t)dedicatedMemorySize { return 0; }
- (void)getDefaultSamplePositions:(MTLSamplePosition *)positions count:(NSUInteger)count { if (positions && count == 1) positions[0] = (MTLSamplePosition){0.5f, 0.5f}; }
- (NSUInteger)getTimestampFrequency { return 0; }
- (NSUInteger)gpuCoreCount { return 0; }
- (MTLSizeAndAlign)heapAccelerationStructureSizeAndAlignWithDescriptor:(MTLAccelerationStructureDescriptor *)desc { return (MTLSizeAndAlign){0}; }
- (MTLSizeAndAlign)heapAccelerationStructureSizeAndAlignWithSize:(NSUInteger)size { return (MTLSizeAndAlign){0}; }
- (MTLSizeAndAlign)heapBufferSizeAndAlignWithLength:(NSUInteger)len options:(MTLResourceOptions)opt { return (MTLSizeAndAlign){0}; }
- (MTLSizeAndAlign)heapTextureSizeAndAlignWithDescriptor:(MTLTextureDescriptor *)d { return (MTLSizeAndAlign){0}; }
- (BOOL)isQuadDataSharingSupported { return NO; }
- (NSUInteger)maxArgumentBufferSamplerCount { return 0; }
- (NSUInteger)maxColorAttachments { return 1; }
- (NSUInteger)maxComputeBuffers { return 0; }
- (NSUInteger)maxComputeSamplers { return 0; }
- (NSUInteger)maxComputeTextures { return 0; }
- (NSUInteger)maxComputeThreadgroupMemory { return 0; }
- (NSUInteger)maxComputeThreadsPerThreadgroup { return 0; }
- (NSUInteger)maxFragmentBuffers { return 31; }
- (NSUInteger)maxFragmentSamplers { return 31; }
- (NSUInteger)maxFragmentTextures { return 31; }
- (NSUInteger)maxInlineBytes { return 4096; }
- (NSUInteger)maxSampleCount { return 1; }
- (NSUInteger)maxTextureArrayLength { return 1; }
- (NSUInteger)maxTextureDepth3D { return 0; }
- (NSUInteger)maxTextureDimension2D { return 8192; }
- (NSUInteger)maxTextureDimension3D { return 0; }
- (NSUInteger)maxTextureDimensionCube { return 0; }
- (NSUInteger)maxTextureHeight2D { return 8192; }
- (NSUInteger)maxTextureHeight3D { return 0; }
- (NSUInteger)maxTextureLayers { return 1; }
- (NSUInteger)maxTextureMipLevels { return 1; }
- (NSUInteger)maxTextureWidth1D { return 0; }
- (NSUInteger)maxTextureWidth2D { return 8192; }
- (NSUInteger)maxTextureWidth3D { return 0; }
- (NSUInteger)maxTextureWidthCube { return 0; }
- (NSUInteger)maxThreadgroupMemoryLength { return 0; }
- (NSUInteger)maxVertexAttributes { return 16; }
- (NSUInteger)maxVertexBuffers { return 31; }
- (NSUInteger)maxVertexSamplers { return 31; }
- (NSUInteger)maxVertexTextures { return 31; }
- (NSUInteger)maxViewports { return 1; }
- (NSUInteger)maximumConcurrentCompilationTaskCount { return 1; }
- (NSUInteger)minimumLinearTextureAlignmentForPixelFormat:(MTLPixelFormat)fmt { return 0; }
- (NSUInteger)minimumTextureBufferAlignmentForPixelFormat:(NSUInteger)a0 { return 0; }
- (id<MTLAccelerationStructure>)newAccelerationStructureWithDescriptor:(MTLAccelerationStructureDescriptor *)desc { missing(self, _cmd); return nil; }
- (id<MTLAccelerationStructure>)newAccelerationStructureWithSize:(NSUInteger)size { missing(self, _cmd); return nil; }
- (id<MTLArgumentEncoder>)newArgumentEncoderWithArguments:(NSArray<MTLArgumentDescriptor *> *)args { missing(self, _cmd); return nil; }
- (id<MTLBinaryArchive>)newBinaryArchiveWithDescriptor:(MTLBinaryArchiveDescriptor *)d error:(NSError **)err { if (err) *err = unavailable(self, _cmd); return nil; }
- (id)newBufferWithDescriptor:(id)a0 { missing(self, _cmd); return nil; }
- (id)newBufferWithIOSurface:(IOSurfaceRef)a0 { missing(self, _cmd); return nil; }
- (void)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d completionHandler:(MTLNewComputePipelineStateCompletionHandler)h { if (h) h(nil, unavailable(self, _cmd)); }
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d error:(NSError **)err { if (err) *err = unavailable(self, _cmd); return nil; }
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d options:(MTLPipelineOption)o reflection:(MTLAutoreleasedComputePipelineReflection *)r error:(NSError **)err { if (r) *r = nil; if (err) *err = unavailable(self, _cmd); return nil; }
- (id<MTLComputePipelineState>)newComputePipelineStateWithFunction:(id<MTLFunction>)fn options:(MTLPipelineOption)o reflection:(MTLAutoreleasedComputePipelineReflection *)r error:(NSError **)err { if (r) *r = nil; if (err) *err = unavailable(self, _cmd); return nil; }
- (id<MTLCounterSampleBuffer>)newCounterSampleBufferWithDescriptor:(MTLCounterSampleBufferDescriptor *)desc error:(NSError **)err { if (err) *err = unavailable(self, _cmd); return nil; }
- (id<MTLLibrary>)newDefaultLibrary { missing(self, _cmd); return nil; }
- (id<MTLLibrary>)newDefaultLibraryWithBundle:(NSBundle *)b error:(NSError **)err { if (err) *err = unavailable(self, _cmd); return nil; }
- (id<MTLDynamicLibrary>)newDynamicLibrary:(id<MTLLibrary>)lib error:(NSError **)err { if (err) *err = unavailable(self, _cmd); return nil; }
- (id<MTLDynamicLibrary>)newDynamicLibraryWithURL:(NSURL *)url error:(NSError **)err { if (err) *err = unavailable(self, _cmd); return nil; }
- (id<MTLIndirectCommandBuffer>)newIndirectCommandBufferWithDescriptor:(MTLIndirectCommandBufferDescriptor *)d maxCommandCount:(NSUInteger)n options:(MTLResourceOptions)o { missing(self, _cmd); return nil; }
- (id)newIndirectCommandBufferWithDescriptor:(id)a0 maxCount:(NSUInteger)a1 options:(NSUInteger)a2 { missing(self, _cmd); return nil; }
- (id)newIndirectComputeCommandEncoderWithBuffer:(id)a0 { missing(self, _cmd); return nil; }
- (id)newIndirectRenderCommandEncoderWithBuffer:(id)a0 { missing(self, _cmd); return nil; }
- (id)newLibraryWithCIFilters:(id)fns imageFilterFunctionInfo:(const void *)info error:(NSError **)err { if (err) *err = unavailable(self, _cmd); return nil; }
- (id<MTLLibrary>)newLibraryWithDAG:(NSString *)dag functions:(NSArray *)fns error:(NSError **)err { if (err) *err = unavailable(self, _cmd); return nil; }
- (id)newLibraryWithImageFilterFunctionsSPI:(id)fns imageFilterFunctionInfo:(const void *)info error:(NSError **)err { if (err) *err = unavailable(self, _cmd); return nil; }
- (id<MTLLibrary>)newLibraryWithStitchedDescriptor:(id)desc destinationBinaryArchive:(id)archive error:(NSError **)err { if (err) *err = unavailable(self, _cmd); return nil; }
- (id<MTLLibrary>)newLibraryWithStitchedDescriptor:(id)desc error:(NSError **)err { if (err) *err = unavailable(self, _cmd); return nil; }
- (id<MTLLibrary>)newLibraryWithStitchedDescriptorSPI:(id)desc error:(NSError **)err { if (err) *err = unavailable(self, _cmd); return nil; }
- (id)newMotionEstimationPipelineWithDescriptor:(id)a0 { missing(self, _cmd); return nil; }
- (id<MTLRasterizationRateMap>)newRasterizationRateMapWithDescriptor:(MTLRasterizationRateMapDescriptor *)descriptor { missing(self, _cmd); return nil; }
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithTileDescriptor:(MTLTileRenderPipelineDescriptor *)d options:(MTLPipelineOption)o reflection:(MTLAutoreleasedRenderPipelineReflection *)r error:(NSError **)err { if (r) *r = nil; if (err) *err = unavailable(self, _cmd); return nil; }
- (id<MTLTexture>)newSharedTextureWithHandle:(MTLSharedTextureHandle *)h { missing(self, _cmd); return nil; }
- (id)newVisibleFunctionTableWithDescriptor:(id)a0 { missing(self, _cmd); return nil; }
- (uint64_t)queryTimestampFrequency { return 0; }
- (void)receive:(id)a0 { missing(self, _cmd); }
- (uint64_t)recommendedMaxWorkingSetSize { return 0; }
- (void)reserveResourceIndicesForResourceType:(NSUInteger)a0 indices:(NSUInteger *)a1 indexCount:(NSUInteger)a2 { missing(self, _cmd); }
- (NSUInteger)resourcePatchingTypeForResourceType:(NSUInteger)a0 { return 0; }
- (void)sampleTimestamps:(MTLTimestamp *)cpu gpuTimestamp:(MTLTimestamp *)gpu { if (cpu) *cpu = 0; if (gpu) *gpu = 0; }
- (void)setMetalAssertionsEnabled:(BOOL)a0 { missing(self, _cmd); }
- (void)setShouldMaximizeConcurrentCompilation:(BOOL)v { missing(self, _cmd); }
- (BOOL)shouldMaximizeConcurrentCompilation { return NO; }
- (NSUInteger)singleFPConfig { return 0; }
- (NSUInteger)sparseTileSizeInBytes { return 0; }
- (NSUInteger)sparseTileSizeInBytesForSparsePageSize:(NSInteger)pageSize { return 0; }
- (MTLSize)sparseTileSizeWithTextureType:(NSUInteger)a0 pixelFormat:(NSUInteger)a1 sampleCount:(NSUInteger)a2 { return (MTLSize){0}; }
- (MTLSize)sparseTileSizeWithTextureType:(NSUInteger)a0 pixelFormat:(NSUInteger)a1 sampleCount:(NSUInteger)a2 sparsePageSize:(NSInteger)a3 { return (MTLSize){0}; }
- (BOOL)supportsArgumentBuffers { return NO; }
- (BOOL)supportsCompute { return NO; }
- (BOOL)supportsCounterSampling:(MTLCounterSamplingPoint)p { return NO; }
- (BOOL)supportsDualSourceBlending { return NO; }
- (BOOL)supportsEvents { return NO; }
- (BOOL)supportsFences { return NO; }
- (BOOL)supportsFunctionPointers { return NO; }
- (BOOL)supportsFunctionPointersFromRender { return NO; }
- (BOOL)supportsHeaps { return NO; }
- (BOOL)supportsIndirectCommandBuffers { return NO; }
- (BOOL)supportsInt64 { return NO; }
- (BOOL)supportsMSAA { return NO; }
- (BOOL)supportsPrimitiveMotionBlur { return NO; }
- (BOOL)supportsQueryTextureLOD { return NO; }
- (BOOL)supportsRasterizationRateMapWithLayerCount:(NSUInteger)count { return NO; }
- (BOOL)supportsRaytracingFromRender { return NO; }
- (BOOL)supportsSampleCount:(NSUInteger)n { return n == 1; }
- (BOOL)supportsSharedEvents { return NO; }
- (BOOL)supportsSparseTextures { return NO; }
- (BOOL)supportsTessellation { return NO; }
- (BOOL)supportsTextureBuffers { return NO; }
- (BOOL)supportsTileShaders { return NO; }
- (BOOL)supportsVertexAmplificationCount:(NSUInteger)count { return NO; }
- (id)targetDeviceArchitecture { missing(self, _cmd); return nil; }
- (MTLSize)tileSizeWithTextureType:(NSUInteger)a0 pixelFormat:(NSUInteger)a1 sampleCount:(NSUInteger)a2 { return (MTLSize){0}; }
- (NSString *)vendorName { return @"NVIDIA"; }
@end

@interface AnswersTVQueue : NSObject @end
@implementation AnswersTVQueue
- (id<MTLCommandBuffer>)commandBufferWithDescriptor:(MTLCommandBufferDescriptor *)d { return d.retainedReferences && !d.errorOptions ? [(id<MTLCommandQueue>)self commandBuffer] : nil; }
- (id<MTLCommandBuffer>)commandBufferWithUnretainedReferences { missing(self, _cmd); return nil; }
- (id)completionQueue { missing(self, _cmd); return nil; }
- (NSUInteger)getBackgroundGPUPriority { return 0; }
- (NSUInteger)getGPUPriority { return 0; }
- (void)insertDebugCaptureBoundary { missing(self, _cmd); }
- (NSUInteger)maxCommandBufferCount {
    // Flight.h uses an anonymous pair. Only limit is immutable after creation.
    typedef struct { unsigned count, limit; } Quota;
    Ivar iv = class_getInstanceVariable(object_getClass(self), "quota");
    if (!iv || strcmp(ivar_getTypeEncoding(iv), @encode(Quota))) {
        missing(self, _cmd);
        return 0;
    }
    unsigned limit;
    const char *bytes = (__bridge const void *)self;
    memcpy(&limit, bytes + ivar_getOffset(iv) + offsetof(Quota, limit), sizeof limit);
    return limit;
}
- (BOOL)setBackgroundGPUPriority:(NSUInteger)priority { return NO; }
- (void)setCompletionQueue:(id)q { missing(self, _cmd); }
- (BOOL)setGPUPriority:(NSUInteger)priority { return NO; }
- (void)setSubmissionQueue:(id)q { missing(self, _cmd); }
@end

@interface AnswersTVCommand : NSObject @end
@implementation AnswersTVCommand
- (CFTimeInterval)GPUEndTime { return 0; }
- (CFTimeInterval)GPUStartTime { return 0; }
- (id<MTLAccelerationStructureCommandEncoder>)accelerationStructureCommandEncoder { missing(self, _cmd); return nil; }
- (id<MTLAccelerationStructureCommandEncoder>)accelerationStructureCommandEncoderWithDescriptor:(id)d { missing(self, _cmd); return nil; }
- (id<MTLBlitCommandEncoder>)blitCommandEncoderWithDescriptor:(MTLBlitPassDescriptor *)d {
    for (NSUInteger i = 0; i < 4; ++i)
        if (d.sampleBufferAttachments[i].sampleBuffer) { reject(self, _cmd); return nil; }
    return [(id<MTLCommandBuffer>)self blitCommandEncoder];
}
- (void)commitAndHold { [(id<MTLCommandBuffer>)self commit]; }
- (BOOL)commitAndWaitUntilSubmitted {
    id<MTLCommandBuffer> cb = (id)self;
    [cb commit];
    // Our pictures reach the IOSurface when the commands complete, not when they are scheduled, and the display pipe copies
    // the surface right after this returns. NullMoth waits for completion here as well (plugin/NVMTLObjects.m:7771).
    [cb waitUntilCompleted];
    return cb.status == MTLCommandBufferStatusCompleted && !cb.error;
}
- (id<MTLComputeCommandEncoder>)computeCommandEncoderWithDescriptor:(MTLComputePassDescriptor *)d { missing(self, _cmd); return nil; }
- (id<MTLComputeCommandEncoder>)computeCommandEncoderWithDispatchType:(MTLDispatchType)t { missing(self, _cmd); return nil; }
- (void)encodeSignalEvent:(id<MTLEvent>)e value:(uint64_t)v { reject(self, _cmd); }
- (void)encodeWaitForEvent:(id<MTLEvent>)e value:(uint64_t)v { reject(self, _cmd); }
- (void)enqueue { missing(self, _cmd); }
- (MTLCommandBufferErrorOption)errorOptions { return 0; }
- (unsigned long long)globalTraceObjectID { return 0; }
- (CFTimeInterval)kernelEndTime { return 0; }
- (CFTimeInterval)kernelStartTime { return 0; }
- (id<MTLLogContainer>)logs { missing(self, _cmd); return nil; }
- (id<MTLParallelRenderCommandEncoder>)parallelRenderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)d { missing(self, _cmd); return nil; }
- (void)presentDrawable:(id<MTLDrawable>)drawable atTime:(CFTimeInterval)t { reject(self, _cmd); }
- (unsigned long long)protectionOptions { return 0; }
- (id<MTLResourceStateCommandEncoder>)resourceStateCommandEncoder { missing(self, _cmd); return nil; }
- (id<MTLResourceStateCommandEncoder>)resourceStateCommandEncoderWithDescriptor:(MTLResourceStatePassDescriptor *)d { missing(self, _cmd); return nil; }
- (void)setProtectionOptions:(unsigned long long)o { if (o) reject(self, _cmd); }
- (NSMutableDictionary *)userDictionary {
    @synchronized (self) {
        id d = objc_getAssociatedObject(self, _cmd);
        if (!d) {
            d = [NSMutableDictionary new];
            objc_setAssociatedObject(self, _cmd, d, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        }
        return d;
    }
}
@end

@interface AnswersTVBuffer : NSObject @end
@implementation AnswersTVBuffer
- (void)addDebugMarker:(NSString *)m range:(NSRange)r { missing(self, _cmd); }
- (NSUInteger)allocatedSize { return [(id<MTLBuffer>)self length]; }
- (void)didModifyRange:(NSRange)r {  }
- (uint64_t)gpuAddress { return 0; }
- (MTLHazardTrackingMode)hazardTrackingMode { return 0; }
- (id<MTLHeap>)heap { missing(self, _cmd); return nil; }
- (NSUInteger)heapOffset { return 0; }
- (instancetype)initStandinWithDevice:(id)device bytesNoCopy:(void *)bytes length:(NSUInteger)length deallocator:(void (^)(void *, NSUInteger))deallocator { missing(self, _cmd); return nil; }
- (IOSurfaceRef)iosurface { missing(self, _cmd); return nil; }
- (BOOL)isAliasable { return NO; }
- (BOOL)isComplete { return NO; }
- (BOOL)isWriteComplete { return NO; }
- (void)makeAliasable { missing(self, _cmd); }
- (id<MTLBuffer>)newRemoteBufferViewForDevice:(id<MTLDevice>)d { missing(self, _cmd); return nil; }
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d offset:(NSUInteger)offset bytesPerRow:(NSUInteger)bpr { missing(self, _cmd); return nil; }
- (id<MTLTexture>)newTiledTextureWithDescriptor:(MTLTextureDescriptor *)d offset:(NSUInteger)offset bytesPerRow:(NSUInteger)bpr { missing(self, _cmd); return nil; }
- (id<MTLBuffer>)remoteStorageBuffer { missing(self, _cmd); return nil; }
- (void)removeAllDebugMarkers { missing(self, _cmd); }
- (MTLResourceOptions)resourceOptions { return [(id<MTLResource>)self storageMode] << MTLResourceStorageModeShift; }
- (kern_return_t)setOwnerWithIdentity:(mach_port_t)t { return KERN_NOT_SUPPORTED; }
- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)s { return MTLPurgeableStateNonVolatile; }
- (void)setResponsibleProcess:(int)pid { missing(self, _cmd); }
- (void)waitUntilComplete { missing(self, _cmd); }
@end

@interface AnswersTVTexture : NSObject @end
@implementation AnswersTVTexture
- (void)addDebugMarker:(NSString *)m range:(NSRange)r { missing(self, _cmd); }
- (NSUInteger)allocatedSize { return 0; }
- (BOOL)allowGPUOptimizedContents { return NO; }
- (id<MTLBuffer>)buffer { missing(self, _cmd); return nil; }
- (NSUInteger)bufferBytesPerRow { return 0; }
- (NSUInteger)bufferOffset { return 0; }
- (MTLCPUCacheMode)cpuCacheMode { return 0; }
- (NSUInteger)firstMipmapInTail { return 0; }
- (MTLHazardTrackingMode)hazardTrackingMode { return 0; }
- (id<MTLHeap>)heap { missing(self, _cmd); return nil; }
- (NSUInteger)heapOffset { return 0; }
- (BOOL)isAliasable { return NO; }
- (BOOL)isComplete { return NO; }
- (BOOL)isFramebufferOnly { return NO; }
- (BOOL)isShareable { return NO; }
- (BOOL)isSparse { return NO; }
- (BOOL)isWriteComplete { return NO; }
- (void)makeAliasable { missing(self, _cmd); }
- (id<MTLTexture>)newRemoteTextureViewForDevice:(id<MTLDevice>)d { missing(self, _cmd); return nil; }
- (id)newSharedTextureHandle { missing(self, _cmd); return nil; }
- (id<MTLTexture>)newTextureViewWithDescriptor:(id)d { missing(self, _cmd); return nil; }
- (id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)f textureType:(MTLTextureType)tt levels:(NSRange)levels slices:(NSRange)slices swizzle:(MTLTextureSwizzleChannels)sw {
    MTLTextureSwizzleChannels plain = identity();
    if (memcmp(&plain, &sw, sizeof sw)) return nil;
    return [(id<MTLTexture>)self newTextureViewWithPixelFormat:f textureType:tt levels:levels slices:slices];
}
- (unsigned long long)protectionOptions { return 0; }
- (id<MTLTexture>)remoteStorageTexture { missing(self, _cmd); return nil; }
- (void)removeAllDebugMarkers { missing(self, _cmd); }
- (MTLResourceOptions)resourceOptions { return [(id<MTLResource>)self storageMode] << MTLResourceStorageModeShift; }
- (id<MTLResource>)rootResource {
    id<MTLTexture> t = (id)self;
    while (t.parentTexture) t = t.parentTexture;
    return t;
}
- (kern_return_t)setOwnerWithIdentity:(mach_port_t)t { return KERN_NOT_SUPPORTED; }
- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)s { return MTLPurgeableStateNonVolatile; }
- (void)setResponsibleProcess:(int)pid { missing(self, _cmd); }
- (MTLTextureSwizzleChannels)swizzle { return identity(); }
- (uint32_t)swizzleKey { return 0; }
- (NSUInteger)tailSizeInBytes { return 0; }
- (void)waitUntilComplete { missing(self, _cmd); }
@end

@interface AnswersTVFunction : NSObject @end
@implementation AnswersTVFunction
- (NSArray *)arguments { missing(self, _cmd); return nil; }
- (const void *)bitCodeHash { return 0; }
- (NSDictionary<NSString *, MTLFunctionConstant *> *)functionConstantsDictionary { return @{}; }
- (NSArray *)importedLibraries { missing(self, _cmd); return nil; }
- (id<MTLArgumentEncoder>)newArgumentEncoderWithBufferIndex:(NSUInteger)index { missing(self, _cmd); return nil; }
- (id<MTLArgumentEncoder>)newArgumentEncoderWithBufferIndex:(NSUInteger)index reflection:(MTLAutoreleasedArgument *)reflection { if (reflection) *reflection = nil; return nil; }
- (id<MTLFunction>)newFunctionWithPluginData:(NSData *)pd bitcodeType:(unsigned char)bt { missing(self, _cmd); return nil; }
- (MTLFunctionOptions)options { return 0; }
- (NSInteger)patchControlPointCount { return 0; }
- (MTLPatchType)patchType { return 0; }
- (id)reflectionWithOptions:(NSUInteger)o { missing(self, _cmd); return nil; }
- (id)returnType { missing(self, _cmd); return nil; }
- (NSArray<MTLAttribute *> *)stageInputAttributes { missing(self, _cmd); return nil; }
- (NSArray<MTLVertexAttribute *> *)vertexAttributes { missing(self, _cmd); return nil; }
@end

@interface AnswersTVLibrary : NSObject @end
@implementation AnswersTVLibrary
- (NSArray<NSString *> *)externFunctionNames { return @[]; }
- (NSString *)installName { missing(self, _cmd); return nil; }
- (id)newExternFunctionWithName:(NSString *)name { missing(self, _cmd); return nil; }
- (void)newFunctionWithDescriptor:(id)desc completionHandler:(void (^)(id<MTLFunction>, NSError *))handler {
    if (!handler) return;
    NSError *error = nil;
    id fn = [(id<MTLLibrary>)self newFunctionWithDescriptor:desc error:&error];
    handler(fn, error);
}
- (id<MTLFunction>)newFunctionWithDescriptor:(id)desc error:(NSError **)error {
    MTLFunctionDescriptor *d = desc;
    return lookup(self, d.options || d.constantValues || d.specializedName || d.binaryArchives.count ? nil : d.name, error, _cmd);
}
- (void)newFunctionWithName:(NSString *)name constantValues:(MTLFunctionConstantValues *)cv completionHandler:(void (^)(id<MTLFunction>, NSError *))handler {
    if (!handler) return;
    NSError *error = nil;
    id fn = [(id<MTLLibrary>)self newFunctionWithName:name constantValues:cv error:&error];
    handler(fn, error);
}
- (id<MTLFunction>)newFunctionWithName:(NSString *)name constantValues:(MTLFunctionConstantValues *)cv error:(NSError **)error { return lookup(self, cv ? nil : name, error, _cmd); }
- (MTLLibraryType)type { return 0; }
@end

@interface AnswersTVRenderState : NSObject @end
@implementation AnswersTVRenderState
- (id<MTLFunctionHandle>)functionHandleWithFunction:(id<MTLFunction>)f stage:(MTLRenderStages)st { missing(self, _cmd); return nil; }
- (NSUInteger)imageblockMemoryLengthForDimensions:(MTLSize)d { return 0; }
- (NSUInteger)imageblockSampleLength { return 0; }
- (NSUInteger)maxTotalThreadsPerThreadgroup { return 0; }
- (NSUInteger)meshThreadExecutionWidth { return 0; }
- (id<MTLIntersectionFunctionTable>)newIntersectionFunctionTableWithDescriptor:(MTLIntersectionFunctionTableDescriptor *)d stage:(MTLRenderStages)st { missing(self, _cmd); return nil; }
- (id<MTLVisibleFunctionTable>)newVisibleFunctionTableWithDescriptor:(MTLVisibleFunctionTableDescriptor *)d stage:(MTLRenderStages)st { missing(self, _cmd); return nil; }
- (NSUInteger)objectThreadExecutionWidth { return 0; }
- (MTLSize)requiredThreadsPerTileThreadgroup { return (MTLSize){0}; }
- (BOOL)supportIndirectCommandBuffers { return NO; }
- (NSUInteger)threadExecutionWidth { return 0; }
- (BOOL)threadgroupSizeMatchesTileSize { return NO; }
@end

@interface AnswersTVRender : NSObject @end
@implementation AnswersTVRender
- (id<MTLCommandBuffer>)commandBuffer { return encoderOwner(self); }
- (void)dispatchThreadsPerTile:(MTLSize)threadsPerTile { reject(self, _cmd); }
- (void)drawIndexedPatches:(NSUInteger)n patchIndexBuffer:(id<MTLBuffer>)pib patchIndexBufferOffset:(NSUInteger)pibOff controlPointIndexBuffer:(id<MTLBuffer>)cpib controlPointIndexBufferOffset:(NSUInteger)cpibOff indirectBuffer:(id<MTLBuffer>)ind indirectBufferOffset:(NSUInteger)indOff { reject(self, _cmd); }
- (void)drawIndexedPatches:(NSUInteger)n patchStart:(NSUInteger)start patchCount:(NSUInteger)count patchIndexBuffer:(id<MTLBuffer>)pib patchIndexBufferOffset:(NSUInteger)pibOff controlPointIndexBuffer:(id<MTLBuffer>)cpib controlPointIndexBufferOffset:(NSUInteger)cpibOff instanceCount:(NSUInteger)instances baseInstance:(NSUInteger)base { reject(self, _cmd); }
- (void)drawIndexedPrimitives:(MTLPrimitiveType)type indexType:(MTLIndexType)it indexBuffer:(id<MTLBuffer>)idx indexBufferOffset:(NSUInteger)ioff indirectBuffer:(id<MTLBuffer>)buf indirectBufferOffset:(NSUInteger)off { reject(self, _cmd); }
- (void)drawPatches:(NSUInteger)n patchIndexBuffer:(id<MTLBuffer>)pib patchIndexBufferOffset:(NSUInteger)pibOff indirectBuffer:(id<MTLBuffer>)ind indirectBufferOffset:(NSUInteger)indOff { reject(self, _cmd); }
- (void)drawPatches:(NSUInteger)n patchStart:(NSUInteger)start patchCount:(NSUInteger)count patchIndexBuffer:(id<MTLBuffer>)pib patchIndexBufferOffset:(NSUInteger)pibOff instanceCount:(NSUInteger)instances baseInstance:(NSUInteger)base { reject(self, _cmd); }
- (void)drawPrimitives:(MTLPrimitiveType)type indirectBuffer:(id<MTLBuffer>)buf indirectBufferOffset:(NSUInteger)off { reject(self, _cmd); }
- (void)executeCommandsInBuffer:(id<MTLIndirectCommandBuffer>)icb indirectBuffer:(id<MTLBuffer>)ib indirectBufferOffset:(NSUInteger)ioff { reject(self, _cmd); }
- (void)executeCommandsInBuffer:(id<MTLIndirectCommandBuffer>)icb withRange:(NSRange)r { reject(self, _cmd); }
- (unsigned long long)globalTraceObjectID { return 0; }
- (void)memoryBarrierWithResources:(const id<MTLResource> __unsafe_unretained [])r count:(NSUInteger)n afterStages:(MTLRenderStages)a beforeStages:(MTLRenderStages)b { reject(self, _cmd); }
- (void)memoryBarrierWithScope:(MTLBarrierScope)scope afterStages:(MTLRenderStages)a beforeStages:(MTLRenderStages)b { reject(self, _cmd); }
- (void)sampleCountersInBuffer:(id)sb atSampleIndex:(NSUInteger)i withBarrier:(BOOL)b { reject(self, _cmd); }
- (void)setColorAttachmentMap:(id)map { reject(self, _cmd); }
- (void)setColorStoreAction:(MTLStoreAction)a atIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setColorStoreActionOptions:(MTLStoreActionOptions)x atIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setDepthBias:(float)bias slopeScale:(float)slope clamp:(float)clamp { if (bias || slope || clamp) reject(self, _cmd); }
- (void)setDepthCleared { missing(self, _cmd); }
- (void)setDepthClipMode:(MTLDepthClipMode)mode { if (mode != MTLDepthClipModeClip) reject(self, _cmd); }
- (void)setDepthStoreAction:(MTLStoreAction)a { reject(self, _cmd); }
- (void)setDepthStoreActionOptions:(MTLStoreActionOptions)x { reject(self, _cmd); }
- (void)setDepthTestMinBound:(float)lo maxBound:(float)hi { reject(self, _cmd); }
- (void)setFragmentAccelerationStructure:(id<MTLAccelerationStructure>)as atBufferIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setFragmentIntersectionFunctionTable:(id<MTLIntersectionFunctionTable>)t atBufferIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setFragmentIntersectionFunctionTables:(const id<MTLIntersectionFunctionTable> __unsafe_unretained [])ts withBufferRange:(NSRange)r { reject(self, _cmd); }
- (void)setFragmentSamplerState:(id<MTLSamplerState>)ss lodMinClamp:(float)lo lodMaxClamp:(float)hi atIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setFragmentSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])ss lodMinClamps:(const float *)lo lodMaxClamps:(const float *)hi withRange:(NSRange)r { reject(self, _cmd); }
- (void)setFragmentVisibleFunctionTable:(id<MTLVisibleFunctionTable>)t atBufferIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setFragmentVisibleFunctionTables:(const id<MTLVisibleFunctionTable> __unsafe_unretained [])ts withBufferRange:(NSRange)r { reject(self, _cmd); }
- (void)setLineWidth:(float)w { if (w != 1) reject(self, _cmd); }
- (void)setPrimitiveRestartEnabled:(BOOL)enabled index:(NSUInteger)index { reject(self, _cmd); }
- (void)setProvokingVertexMode:(NSUInteger)mode { reject(self, _cmd); }
- (void)setStencilCleared { missing(self, _cmd); }
- (void)setStencilFrontReferenceValue:(uint32_t)f backReferenceValue:(uint32_t)b { reject(self, _cmd); }
- (void)setStencilReferenceValue:(uint32_t)ref { reject(self, _cmd); }
- (void)setStencilStoreAction:(MTLStoreAction)a { reject(self, _cmd); }
- (void)setStencilStoreActionOptions:(MTLStoreActionOptions)x { reject(self, _cmd); }
- (void)setTessellationFactorBuffer:(id<MTLBuffer>)buffer offset:(NSUInteger)offset instanceStride:(NSUInteger)instanceStride { reject(self, _cmd); }
- (void)setTessellationFactorScale:(float)scale { reject(self, _cmd); }
- (void)setThreadgroupMemoryLength:(NSUInteger)length offset:(NSUInteger)offset atIndex:(NSUInteger)index { reject(self, _cmd); }
- (void)setTileAccelerationStructure:(id<MTLAccelerationStructure>)a atBufferIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setTileBuffer:(id<MTLBuffer>)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index { reject(self, _cmd); }
- (void)setTileBufferOffset:(NSUInteger)offset atIndex:(NSUInteger)index { reject(self, _cmd); }
- (void)setTileBuffers:(const id<MTLBuffer> __unsafe_unretained [])buffers offsets:(const NSUInteger [])offsets withRange:(NSRange)range { reject(self, _cmd); }
- (void)setTileBytes:(const void *)bytes length:(NSUInteger)length atIndex:(NSUInteger)index { reject(self, _cmd); }
- (void)setTileIntersectionFunctionTable:(id<MTLIntersectionFunctionTable>)t atBufferIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setTileIntersectionFunctionTables:(const id<MTLIntersectionFunctionTable> __unsafe_unretained [])ts withBufferRange:(NSRange)r { reject(self, _cmd); }
- (void)setTileSamplerState:(id<MTLSamplerState>)sampler atIndex:(NSUInteger)index { reject(self, _cmd); }
- (void)setTileSamplerState:(id<MTLSamplerState>)sampler lodMinClamp:(float)lo lodMaxClamp:(float)hi atIndex:(NSUInteger)index { reject(self, _cmd); }
- (void)setTileSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])samplers lodMinClamps:(const float [])lo lodMaxClamps:(const float [])hi withRange:(NSRange)range { reject(self, _cmd); }
- (void)setTileSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])samplers withRange:(NSRange)range { reject(self, _cmd); }
- (void)setTileTexture:(id<MTLTexture>)texture atIndex:(NSUInteger)index { reject(self, _cmd); }
- (void)setTileTextures:(const id<MTLTexture> __unsafe_unretained [])textures withRange:(NSRange)range { reject(self, _cmd); }
- (void)setTileVisibleFunctionTable:(id<MTLVisibleFunctionTable>)t atBufferIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setTileVisibleFunctionTables:(const id<MTLVisibleFunctionTable> __unsafe_unretained [])ts withBufferRange:(NSRange)r { reject(self, _cmd); }
- (void)setTriangleFillMode:(MTLTriangleFillMode)mode { if (mode != MTLTriangleFillModeFill) reject(self, _cmd); }
- (void)setVertexAccelerationStructure:(id<MTLAccelerationStructure>)as atBufferIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setVertexAmplificationCount:(NSUInteger)count viewMappings:(const MTLVertexAmplificationViewMapping *)m { reject(self, _cmd); }
- (void)setVertexIntersectionFunctionTable:(id<MTLIntersectionFunctionTable>)t atBufferIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setVertexIntersectionFunctionTables:(const id<MTLIntersectionFunctionTable> __unsafe_unretained [])ts withBufferRange:(NSRange)r { reject(self, _cmd); }
- (void)setVertexSamplerState:(id<MTLSamplerState>)ss lodMinClamp:(float)lo lodMaxClamp:(float)hi atIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setVertexSamplerStates:(const id<MTLSamplerState> __unsafe_unretained [])ss lodMinClamps:(const float *)lo lodMaxClamps:(const float *)hi withRange:(NSRange)r { reject(self, _cmd); }
- (void)setVertexVisibleFunctionTable:(id<MTLVisibleFunctionTable>)t atBufferIndex:(NSUInteger)i { reject(self, _cmd); }
- (void)setVertexVisibleFunctionTables:(const id<MTLVisibleFunctionTable> __unsafe_unretained [])ts withBufferRange:(NSRange)r { reject(self, _cmd); }
- (void)setVisibilityResultMode:(MTLVisibilityResultMode)mode offset:(NSUInteger)offset { if (mode != MTLVisibilityResultModeDisabled) reject(self, _cmd); }
- (void)textureBarrier { reject(self, _cmd); }
- (NSUInteger)tileHeight { return 0; }
- (NSUInteger)tileWidth { return 0; }
- (void)updateFence:(id<MTLFence>)f afterStages:(MTLRenderStages)st { reject(self, _cmd); }
- (void)useHeap:(id<MTLHeap>)h { reject(self, _cmd); }
- (void)useHeap:(id<MTLHeap>)h stages:(MTLRenderStages)st { reject(self, _cmd); }
- (void)useHeaps:(const id<MTLHeap> __unsafe_unretained [])h count:(NSUInteger)n { reject(self, _cmd); }
- (void)useHeaps:(const id<MTLHeap> __unsafe_unretained [])h count:(NSUInteger)n stages:(MTLRenderStages)st { reject(self, _cmd); }
- (void)useResource:(id<MTLResource>)r usage:(MTLResourceUsage)u { missing(self, _cmd); }
- (void)useResource:(id<MTLResource>)r usage:(MTLResourceUsage)u stages:(MTLRenderStages)st { missing(self, _cmd); }
- (void)useResources:(const id<MTLResource> __unsafe_unretained [])r count:(NSUInteger)n usage:(MTLResourceUsage)u { missing(self, _cmd); }
- (void)useResources:(const id<MTLResource> __unsafe_unretained [])r count:(NSUInteger)n usage:(MTLResourceUsage)u stages:(MTLRenderStages)st { missing(self, _cmd); }
- (void)waitForFence:(id<MTLFence>)f beforeStages:(MTLRenderStages)st { reject(self, _cmd); }
@end

@interface AnswersTVBlit : NSObject @end
@implementation AnswersTVBlit
- (id<MTLCommandBuffer>)commandBuffer { return encoderOwner(self); }
- (void)copyIndirectCommandBuffer:(id<MTLIndirectCommandBuffer>)src sourceRange:(NSRange)r destination:(id<MTLIndirectCommandBuffer>)dst destinationIndex:(NSUInteger)di { reject(self, _cmd); }
- (void)generateMipmapsForTexture:(id<MTLTexture>)tex { reject(self, _cmd); }
- (unsigned long long)globalTraceObjectID { return 0; }
- (void)optimizeContentsForCPUAccess:(id<MTLTexture>)t { missing(self, _cmd); }
- (void)optimizeContentsForCPUAccess:(id<MTLTexture>)t slice:(NSUInteger)s level:(NSUInteger)l { missing(self, _cmd); }
- (void)optimizeContentsForGPUAccess:(id<MTLTexture>)t { missing(self, _cmd); }
- (void)optimizeContentsForGPUAccess:(id<MTLTexture>)t slice:(NSUInteger)s level:(NSUInteger)l { missing(self, _cmd); }
- (void)optimizeIndirectCommandBuffer:(id<MTLIndirectCommandBuffer>)icb withRange:(NSRange)r { missing(self, _cmd); }
- (void)resetCommandsInBuffer:(id<MTLIndirectCommandBuffer>)icb withRange:(NSRange)r { reject(self, _cmd); }
- (void)resolveCounters:(id)sb inRange:(NSRange)r destinationBuffer:(id<MTLBuffer>)dst destinationOffset:(NSUInteger)off { reject(self, _cmd); }
- (void)sampleCountersInBuffer:(id)sb atSampleIndex:(NSUInteger)i withBarrier:(BOOL)b { reject(self, _cmd); }
- (void)updateFence:(id<MTLFence>)f { reject(self, _cmd); }
- (void)waitForFence:(id<MTLFence>)f { reject(self, _cmd); }
@end

@interface AnswersTVDepth : NSObject @end
@implementation AnswersTVDepth
- (BOOL)readsDepth { return NO; }
- (BOOL)readsStencil { return NO; }
- (BOOL)writesDepth { return NO; }
- (BOOL)writesStencil { return NO; }
@end


// Never patch unrelated classes with a colliding short name.
static Class layerClass(const char *name, Class base) {
    Class cls = objc_lookUpClass(name);
    for (Class c = cls; c; c = class_getSuperclass(c))
        if (c == base) return cls;
    return Nil;
}

static void addAnswers(Class target, Class donor, BOOL overrideInherited) {
    if (!target) return;
    unsigned n = 0;
    Method *methods = class_copyMethodList(donor, &n);
    for (unsigned i = 0; i < n; ++i) {
        Method m = methods[i];
        SEL sel = method_getName(m);
        if (!overrideInherited && class_getInstanceMethod(target, sel)) continue;
        class_addMethod(target, sel, method_getImplementation(m), method_getTypeEncoding(m));
    }
    free(methods);
}

// Called inside openLayer's dispatch_once, before the first superclass init.
// The TV classes are unavailable at bundle +load when the dylib is opened lazily.
void TVKInstallAnswers(Class device) {
    Class base = objc_lookUpClass("TVObject");
    addAnswers(device, [AnswersTVKAccelDevice class], YES);
    addAnswers(layerClass("TVQueue", base), [AnswersTVQueue class], NO);
    addAnswers(layerClass("TVCommand", base), [AnswersTVCommand class], NO);
    addAnswers(layerClass("TVBuffer", base), [AnswersTVBuffer class], NO);
    addAnswers(layerClass("TVTexture", base), [AnswersTVTexture class], NO);
    addAnswers(layerClass("TVFunction", base), [AnswersTVFunction class], NO);
    addAnswers(layerClass("TVLibrary", base), [AnswersTVLibrary class], NO);
    addAnswers(layerClass("TVRenderState", base), [AnswersTVRenderState class], NO);
    addAnswers(layerClass("TVRender", base), [AnswersTVRender class], NO);
    addAnswers(layerClass("TVBlit", base), [AnswersTVBlit class], NO);
    addAnswers(layerClass("TVDepth", base), [AnswersTVDepth class], NO);

    if (base && layerClass("TVDevice", base)) {
        class_replaceMethod(base, @selector(methodSignatureForSelector:), (IMP)signature, "@@::");
        class_replaceMethod(base, @selector(forwardInvocation:), (IMP)forward, "v@:@");
    }
}
