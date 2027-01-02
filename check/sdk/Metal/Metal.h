#pragma once
#import <IOSurface/IOSurface.h>
@class MTLSharedEventHandle, MTLRenderPipelineReflection;
typedef NSUInteger MTLPurgeableState, MTLRenderStages, MTLBarrierScope;
typedef NSUInteger MTLResourceUsage, MTLVisibilityResultMode, MTLStoreActionOptions, MTLCommandBufferErrorOption;
enum { MTLVisibilityResultModeDisabled=0, MTLVisibilityResultModeBoolean=1, MTLVisibilityResultModeCounting=2, MTLCommandBufferErrorOptionNone=0 };
typedef uint8_t MTLTextureSwizzle;
enum { MTLTextureSwizzleRed=2, MTLTextureSwizzleGreen=3, MTLTextureSwizzleBlue=4, MTLTextureSwizzleAlpha=5 };
typedef struct { MTLTextureSwizzle red, green, blue, alpha; } MTLTextureSwizzleChannels;
static inline MTLTextureSwizzleChannels MTLTextureSwizzleChannelsMake(MTLTextureSwizzle r,MTLTextureSwizzle g,MTLTextureSwizzle b,MTLTextureSwizzle a){return (MTLTextureSwizzleChannels){r,g,b,a};}
@protocol MTLLogContainer; @class MTLBlitPassDescriptor;
enum { MTLBarrierScopeBuffers=1, MTLBarrierScopeTextures=2, MTLBarrierScopeRenderTargets=4 };
enum {MTLPurgeableStateKeepCurrent=1,MTLPurgeableStateNonVolatile,MTLPurgeableStateVolatile,MTLPurgeableStateEmpty};
enum {MTLRenderStageVertex=1,MTLRenderStageFragment=2,MTLHeapTypeAutomatic=0};
typedef struct {NSUInteger size,align;} MTLSizeAndAlign;
@interface MTLHeapDescriptor : NSObject
@property NSUInteger size,storageMode,cpuCacheMode,type;
@end
@protocol MTLFence, MTLEvent, MTLSharedEvent, MTLHeap;
typedef NSUInteger MTLReadWriteTextureTier;
enum { MTLReadWriteTextureTierNone };
typedef MTLRenderPipelineReflection *__autoreleasing MTLAutoreleasedRenderPipelineReflection;
/* Public Metal subset used for offline syntax checks. Do not rely on enum values. */
#import <Foundation/Foundation.h>
typedef NSUInteger MTLPixelFormat;
enum { MTLPixelFormatInvalid=0, MTLPixelFormatA8Unorm=1, MTLPixelFormatR8Unorm=10, MTLPixelFormatR16Unorm=20, MTLPixelFormatR16Float=25,
MTLPixelFormatRG8Unorm=30, MTLPixelFormatR32Float=55, MTLPixelFormatRG16Unorm=60, MTLPixelFormatRG16Float=65, MTLPixelFormatRGBA8Unorm=70,
MTLPixelFormatRGBA8Unorm_sRGB=71, MTLPixelFormatBGRA8Unorm=80, MTLPixelFormatBGRA8Unorm_sRGB=81, MTLPixelFormatRGB10A2Unorm=90,
MTLPixelFormatRG11B10Float=92, MTLPixelFormatBGR10A2Unorm=94, MTLPixelFormatRGBA16Unorm=110, MTLPixelFormatRGBA16Float=115,
MTLPixelFormatRG32Float=105, MTLPixelFormatRGBA32Float=125, MTLPixelFormatDepth16Unorm=250, MTLPixelFormatDepth32Float=252, MTLPixelFormatStencil8=253, MTLPixelFormatDepth24Unorm_Stencil8=255, MTLPixelFormatDepth32Float_Stencil8=260,
MTLPixelFormatR8Uint=13, MTLPixelFormatR8Sint=14, MTLPixelFormatR16Uint=23, MTLPixelFormatR16Sint=24, MTLPixelFormatRG8Uint=33, MTLPixelFormatRG8Sint=34, MTLPixelFormatR32Uint=53, MTLPixelFormatR32Sint=54, MTLPixelFormatRG16Uint=63, MTLPixelFormatRG16Sint=64, MTLPixelFormatRGBA8Uint=73, MTLPixelFormatRGBA8Sint=74, MTLPixelFormatRG32Uint=103, MTLPixelFormatRG32Sint=104, MTLPixelFormatRGBA16Uint=113, MTLPixelFormatRGBA16Sint=114, MTLPixelFormatRGBA32Uint=123, MTLPixelFormatRGBA32Sint=124,
MTLPixelFormatR8Snorm=12, MTLPixelFormatR16Snorm=22, MTLPixelFormatRG8Snorm=32, MTLPixelFormatRG16Snorm=62,
MTLPixelFormatRGBA8Snorm=72, MTLPixelFormatRGB10A2Uint=91, MTLPixelFormatRGB9E5Float=93, MTLPixelFormatRGBA16Snorm=112,
MTLPixelFormatBC1_RGBA=130, MTLPixelFormatBC1_RGBA_sRGB=131, MTLPixelFormatBC2_RGBA=132, MTLPixelFormatBC2_RGBA_sRGB=133,
MTLPixelFormatBC3_RGBA=134, MTLPixelFormatBC3_RGBA_sRGB=135, MTLPixelFormatBC4_RUnorm=140, MTLPixelFormatBC4_RSnorm=141,
MTLPixelFormatBC5_RGUnorm=142, MTLPixelFormatBC5_RGSnorm=143, MTLPixelFormatBC6H_RGBFloat=150, MTLPixelFormatBC6H_RGBUfloat=151,
MTLPixelFormatBC7_RGBAUnorm=152, MTLPixelFormatBC7_RGBAUnorm_sRGB=153 };
typedef NSUInteger MTLTextureType;
enum { MTLTextureType1D, MTLTextureType1DArray, MTLTextureType2D, MTLTextureType2DArray, MTLTextureType2DMultisample, MTLTextureType3D, MTLTextureTypeCube, MTLTextureTypeCubeArray };
typedef NSUInteger MTLTextureUsage;
enum { MTLTextureUsageUnknown=0, MTLTextureUsageShaderRead=1, MTLTextureUsageShaderWrite=2, MTLTextureUsageRenderTarget=4, MTLTextureUsagePixelFormatView=16 };
typedef NSUInteger MTLCPUCacheMode;
enum { MTLCPUCacheModeDefaultCache, MTLCPUCacheModeWriteCombined };
typedef NSUInteger MTLStorageMode;
enum { MTLStorageModeShared, MTLStorageModeManaged, MTLStorageModePrivate, MTLStorageModeMemoryless };
typedef NSUInteger MTLHazardTrackingMode;
enum { MTLHazardTrackingModeDefault, MTLHazardTrackingModeUntracked, MTLHazardTrackingModeTracked };
typedef NSUInteger MTLSamplerMinMagFilter;
enum { MTLSamplerMinMagFilterNearest, MTLSamplerMinMagFilterLinear };
typedef NSUInteger MTLSamplerMipFilter;
enum { MTLSamplerMipFilterNotMipmapped, MTLSamplerMipFilterNearest, MTLSamplerMipFilterLinear };
typedef NSUInteger MTLSamplerAddressMode;
enum { MTLSamplerAddressModeClampToEdge, MTLSamplerAddressModeMirrorClampToEdge, MTLSamplerAddressModeRepeat, MTLSamplerAddressModeMirrorRepeat, MTLSamplerAddressModeClampToZero, MTLSamplerAddressModeClampToBorderColor };
typedef NSUInteger MTLFunctionType;
enum { MTLFunctionTypeVertex=1, MTLFunctionTypeFragment, MTLFunctionTypeKernel };
typedef NSUInteger MTLCompareFunction;
enum { MTLCompareFunctionNever, MTLCompareFunctionLess, MTLCompareFunctionEqual, MTLCompareFunctionLessEqual, MTLCompareFunctionGreater, MTLCompareFunctionNotEqual, MTLCompareFunctionGreaterEqual, MTLCompareFunctionAlways };
typedef NSUInteger MTLVertexFormat;
enum { MTLVertexFormatInvalid, MTLVertexFormatFloat, MTLVertexFormatFloat2, MTLVertexFormatFloat3, MTLVertexFormatFloat4, MTLVertexFormatUChar4Normalized, MTLVertexFormatUInt, MTLVertexFormatUInt2, MTLVertexFormatUInt3, MTLVertexFormatUInt4, MTLVertexFormatHalf2, MTLVertexFormatHalf4 };
typedef NSUInteger MTLVertexStepFunction;
enum { MTLVertexStepFunctionConstant, MTLVertexStepFunctionPerVertex, MTLVertexStepFunctionPerInstance };
typedef NSUInteger MTLPrimitiveType;
enum { MTLPrimitiveTypePoint, MTLPrimitiveTypeLine, MTLPrimitiveTypeLineStrip, MTLPrimitiveTypeTriangle, MTLPrimitiveTypeTriangleStrip };
typedef NSUInteger MTLIndexType;
enum { MTLIndexTypeUInt16, MTLIndexTypeUInt32 };
typedef NSUInteger MTLCullMode;
enum { MTLCullModeNone, MTLCullModeFront, MTLCullModeBack };
typedef NSUInteger MTLWinding;
enum { MTLWindingClockwise, MTLWindingCounterClockwise };
typedef NSUInteger MTLTriangleFillMode;
enum { MTLTriangleFillModeFill, MTLTriangleFillModeLines };
typedef NSUInteger MTLLoadAction;
enum { MTLLoadActionDontCare, MTLLoadActionLoad, MTLLoadActionClear };
typedef NSUInteger MTLStoreAction;
enum { MTLStoreActionDontCare, MTLStoreActionStore, MTLStoreActionMultisampleResolve, MTLStoreActionStoreAndMultisampleResolve, MTLStoreActionUnknown };
enum { MTLMultisampleDepthResolveFilterSample0 };
enum { MTLMultisampleStencilResolveFilterSample0 };
typedef NSUInteger MTLBlendFactor;
enum { MTLBlendFactorZero, MTLBlendFactorOne, MTLBlendFactorSourceColor, MTLBlendFactorOneMinusSourceColor, MTLBlendFactorSourceAlpha, MTLBlendFactorOneMinusSourceAlpha, MTLBlendFactorDestinationColor, MTLBlendFactorOneMinusDestinationColor, MTLBlendFactorDestinationAlpha, MTLBlendFactorOneMinusDestinationAlpha, MTLBlendFactorSourceAlphaSaturated, MTLBlendFactorBlendColor, MTLBlendFactorOneMinusBlendColor, MTLBlendFactorBlendAlpha, MTLBlendFactorOneMinusBlendAlpha };
typedef NSUInteger MTLBlendOperation;
enum { MTLBlendOperationAdd, MTLBlendOperationSubtract, MTLBlendOperationReverseSubtract, MTLBlendOperationMin, MTLBlendOperationMax };
typedef NSUInteger MTLColorWriteMask;
enum { MTLColorWriteMaskNone=0, MTLColorWriteMaskAlpha=1, MTLColorWriteMaskBlue=2, MTLColorWriteMaskGreen=4, MTLColorWriteMaskRed=8, MTLColorWriteMaskAll=15 };
typedef NSUInteger MTLCommandBufferStatus;
enum { MTLCommandBufferStatusNotEnqueued, MTLCommandBufferStatusEnqueued, MTLCommandBufferStatusCommitted, MTLCommandBufferStatusScheduled, MTLCommandBufferStatusCompleted, MTLCommandBufferStatusError };
typedef NSUInteger MTLGPUFamily;
enum { MTLGPUFamilyMac1, MTLGPUFamilyMac2 };
typedef NSUInteger MTLFeatureSet;
enum { MTLFeatureSetmacOS_GPUFamily1_v1 };
typedef NSUInteger MTLPrimitiveTopologyClass;
enum { MTLPrimitiveTopologyClassUnspecified, MTLPrimitiveTopologyClassPoint, MTLPrimitiveTopologyClassLine, MTLPrimitiveTopologyClassTriangle };
typedef NSUInteger MTLPurgeableState;
typedef NSUInteger MTLMutability;
enum { MTLMutabilityDefault, MTLMutabilityMutable, MTLMutabilityImmutable };
typedef NSUInteger MTLDepthClipMode;
enum { MTLDepthClipModeClip, MTLDepthClipModeClamp };
typedef NSUInteger MTLLibraryType;
enum { MTLLibraryTypeExecutable, MTLLibraryTypeDynamic };
typedef NSUInteger MTLSamplerBorderColor;
enum { MTLSamplerBorderColorTransparentBlack, MTLSamplerBorderColorOpaqueBlack, MTLSamplerBorderColorOpaqueWhite };
typedef NSUInteger MTLResourceOptions, MTLPipelineOption, MTLBlitOption;
enum { MTLResourceCPUCacheModeDefaultCache=0, MTLResourceCPUCacheModeWriteCombined=1,
MTLResourceStorageModeShared=0, MTLResourceStorageModeManaged=16, MTLResourceStorageModePrivate=32, MTLResourceStorageModeMemoryless=48,
MTLResourceCPUCacheModeShift=0, MTLResourceCPUCacheModeMask=15, MTLResourceStorageModeShift=4,
MTLResourceStorageModeMask=240, MTLResourceHazardTrackingModeMask=768, MTLResourceHazardTrackingModeShift=8,
MTLResourceHazardTrackingModeDefault=0, MTLResourceHazardTrackingModeUntracked=256, MTLResourceHazardTrackingModeTracked=512,
MTLPipelineOptionNone=0, MTLBlitOptionNone=0 };
typedef struct { NSUInteger x,y,z; } MTLOrigin;
typedef struct { NSUInteger width,height,depth; } MTLSize;
typedef struct { MTLOrigin origin; MTLSize size; } MTLRegion;
typedef struct { double red,green,blue,alpha; } MTLClearColor;
typedef struct { double originX,originY,width,height,znear,zfar; } MTLViewport;
typedef struct { NSUInteger x,y,width,height; } MTLScissorRect;
static inline MTLOrigin MTLOriginMake(NSUInteger x,NSUInteger y,NSUInteger z) { return (MTLOrigin){x,y,z}; }
static inline MTLSize MTLSizeMake(NSUInteger w,NSUInteger h,NSUInteger d) { return (MTLSize){w,h,d}; }
static inline MTLRegion MTLRegionMake2D(NSUInteger x,NSUInteger y,NSUInteger w,NSUInteger h) { return (MTLRegion){{x,y,0},{w,h,1}}; }
static inline MTLClearColor MTLClearColorMake(double r,double g,double b,double a) { return (MTLClearColor){r,g,b,a}; }
@protocol MTLDevice, MTLCommandQueue, MTLCommandBuffer, MTLComputeCommandEncoder, MTLRenderCommandEncoder, MTLBlitCommandEncoder;
@protocol MTLBuffer, MTLTexture, MTLSamplerState, MTLLibrary, MTLFunction, MTLDepthStencilState;
@protocol MTLRenderPipelineState, MTLComputePipelineState, MTLDrawable;
@class MTLCompileOptions, MTLStencilDescriptor, MTLStitchedLibraryDescriptor, MTLTileRenderPipelineDescriptor;
@class MTLComputePipelineDescriptor, MTLComputePipelineReflection, MTLRenderPipelineReflection;
typedef void (^MTLCommandBufferHandler)(id<MTLCommandBuffer>);
typedef void (^MTLNewLibraryCompletionHandler)(id<MTLLibrary>, NSError *);
typedef void (^MTLNewRenderPipelineStateCompletionHandler)(id<MTLRenderPipelineState>, NSError *);
typedef void (^MTLNewComputePipelineStateCompletionHandler)(id<MTLComputePipelineState>, NSError *);
typedef void (^MTLNewRenderPipelineStateWithReflectionCompletionHandler)(id<MTLRenderPipelineState>, MTLRenderPipelineReflection *, NSError *);
typedef void (^MTLNewComputePipelineStateWithReflectionCompletionHandler)(id<MTLComputePipelineState>, MTLComputePipelineReflection *, NSError *);
@interface MTLTextureDescriptor : NSObject
+ (instancetype)texture2DDescriptorWithPixelFormat:(MTLPixelFormat)f width:(NSUInteger)w height:(NSUInteger)h mipmapped:(BOOL)m;
@property MTLTextureType textureType;
@property MTLPixelFormat pixelFormat;
@property NSUInteger width,height,depth,mipmapLevelCount,arrayLength,sampleCount;
@property MTLResourceOptions resourceOptions;
@property MTLStorageMode storageMode;
@property MTLCPUCacheMode cpuCacheMode;
@property MTLHazardTrackingMode hazardTrackingMode;
@property MTLTextureUsage usage;
@property BOOL allowGPUOptimizedContents;
@end
@interface MTLSamplerDescriptor : NSObject
@property MTLSamplerMinMagFilter minFilter,magFilter;
@property MTLSamplerMipFilter mipFilter;
@property MTLSamplerAddressMode sAddressMode,tAddressMode,rAddressMode;
@property BOOL normalizedCoordinates,lodAverage,supportArgumentBuffers;
@property float lodMinClamp,lodMaxClamp;
@property NSUInteger maxAnisotropy;
@property MTLCompareFunction compareFunction;
@property MTLSamplerBorderColor borderColor;
@property(copy) NSString *label;
@end
typedef NSUInteger MTLStencilOperation;
enum { MTLStencilOperationKeep, MTLStencilOperationZero, MTLStencilOperationReplace, MTLStencilOperationDecrementWrap=7 };
/* A fresh one compares Always and keeps everything. Declarations cannot show
 * that; metal/tests/descriptors.m checks it against Apple's class on the Mac. */
@interface MTLStencilDescriptor : NSObject
@property MTLCompareFunction stencilCompareFunction;
@property MTLStencilOperation stencilFailureOperation,depthFailureOperation,depthStencilPassOperation;
@property uint32_t readMask,writeMask;
@end
@interface MTLDepthStencilDescriptor : NSObject
@property MTLCompareFunction depthCompareFunction;
@property(getter=isDepthWriteEnabled) BOOL depthWriteEnabled;
/* null_resettable: reading gives a default object, never nil. */
@property(copy) MTLStencilDescriptor *frontFaceStencil,*backFaceStencil;
@property(copy) NSString *label;
@end
@interface MTLVertexAttributeDescriptor : NSObject
@property MTLVertexFormat format;
@property NSUInteger offset,bufferIndex;
@end
@interface MTLVertexBufferLayoutDescriptor : NSObject
@property NSUInteger stride,stepRate;
@property MTLVertexStepFunction stepFunction;
@end
@interface MTLRenderPipelineColorAttachmentDescriptor : NSObject
@property MTLPixelFormat pixelFormat;
@property(getter=isBlendingEnabled) BOOL blendingEnabled;
@property MTLBlendFactor sourceRGBBlendFactor,sourceAlphaBlendFactor,destinationRGBBlendFactor,destinationAlphaBlendFactor;
@property MTLBlendOperation rgbBlendOperation,alphaBlendOperation;
@property MTLColorWriteMask writeMask;
@end
@interface MTLRenderPassAttachmentDescriptor : NSObject
@property(strong) id<MTLTexture> texture,resolveTexture;
@property NSUInteger resolveLevel,resolveSlice,resolveDepthPlane;
@property NSUInteger level,slice,depthPlane;
@property MTLLoadAction loadAction;
@property MTLStoreAction storeAction;
@end
@interface MTLRenderPassColorAttachmentDescriptor : MTLRenderPassAttachmentDescriptor
@property MTLClearColor clearColor;
@end
@interface MTLRenderPassDepthAttachmentDescriptor : MTLRenderPassAttachmentDescriptor
@property NSUInteger depthResolveFilter;
@property double clearDepth;
@end
@interface MTLRenderPassStencilAttachmentDescriptor : MTLRenderPassAttachmentDescriptor
@property NSUInteger stencilResolveFilter;
@property uint32_t clearStencil;
@end
@interface MTLRenderPassColorAttachmentDescriptorArray : NSObject
- (MTLRenderPassColorAttachmentDescriptor *)objectAtIndexedSubscript:(NSUInteger)i;
- (void)setObject:(MTLRenderPassColorAttachmentDescriptor *)o atIndexedSubscript:(NSUInteger)i;
@end
@interface MTLRenderPipelineColorAttachmentDescriptorArray : NSObject
- (MTLRenderPipelineColorAttachmentDescriptor *)objectAtIndexedSubscript:(NSUInteger)i;
- (void)setObject:(MTLRenderPipelineColorAttachmentDescriptor *)o atIndexedSubscript:(NSUInteger)i;
@end
@interface MTLVertexAttributeDescriptorArray : NSObject
- (MTLVertexAttributeDescriptor *)objectAtIndexedSubscript:(NSUInteger)i;
- (void)setObject:(MTLVertexAttributeDescriptor *)o atIndexedSubscript:(NSUInteger)i;
@end
@interface MTLVertexBufferLayoutDescriptorArray : NSObject
- (MTLVertexBufferLayoutDescriptor *)objectAtIndexedSubscript:(NSUInteger)i;
- (void)setObject:(MTLVertexBufferLayoutDescriptor *)o atIndexedSubscript:(NSUInteger)i;
@end
@interface MTLVertexDescriptor : NSObject
+ (instancetype)vertexDescriptor;
@property(readonly) MTLVertexBufferLayoutDescriptorArray *layouts;
@property(readonly) MTLVertexAttributeDescriptorArray *attributes;
@end
@interface MTLRenderPassDescriptor : NSObject
+ (instancetype)renderPassDescriptor;
@property(readonly) MTLRenderPassColorAttachmentDescriptorArray *colorAttachments;
@property(copy) MTLRenderPassDepthAttachmentDescriptor *depthAttachment;
@property(copy) MTLRenderPassStencilAttachmentDescriptor *stencilAttachment;
@property(strong) id<MTLBuffer> visibilityResultBuffer;
@property NSUInteger renderTargetWidth,renderTargetHeight,renderTargetArrayLength;
@end
@class MTLLinkedFunctions;
@interface MTLRenderPipelineDescriptor : NSObject
@property(copy) MTLLinkedFunctions *vertexLinkedFunctions;
@property(copy) MTLLinkedFunctions *fragmentLinkedFunctions;
@property(copy) NSString *label;
@property(strong) id<MTLFunction> vertexFunction,fragmentFunction;
@property(readonly) MTLRenderPipelineColorAttachmentDescriptorArray *colorAttachments;
@property(copy) MTLVertexDescriptor *vertexDescriptor;
@property MTLPixelFormat depthAttachmentPixelFormat,stencilAttachmentPixelFormat;
@property NSUInteger sampleCount,rasterSampleCount;
@property(getter=isAlphaToCoverageEnabled) BOOL alphaToCoverageEnabled;
@property(getter=isAlphaToOneEnabled) BOOL alphaToOneEnabled;
@property(getter=isRasterizationEnabled) BOOL rasterizationEnabled;
@property MTLPrimitiveTopologyClass inputPrimitiveTopology;
@property BOOL supportIndirectCommandBuffers;
@end

@protocol MTLFence <NSObject>
@end
@protocol MTLEvent <NSObject>
@end
@interface MTLSharedEventListener:NSObject
@property(readonly) dispatch_queue_t dispatchQueue;
- (instancetype)initWithDispatchQueue:(dispatch_queue_t)queue;
@end
typedef void (^MTLSharedEventNotificationBlock)(id<MTLSharedEvent>,uint64_t);
@protocol MTLSharedEvent <MTLEvent>
@property uint64_t signaledValue;
- (MTLSharedEventHandle *)newSharedEventHandle;
- (void)notifyListener:(MTLSharedEventListener *)listener atValue:(uint64_t)v block:(MTLSharedEventNotificationBlock)b;
@end
@protocol MTLHeap <NSObject>
@property(readonly) NSUInteger size,usedSize,currentAllocatedSize;
- (NSUInteger)maxAvailableSizeWithAlignment:(NSUInteger)a;
- (MTLPurgeableState)setPurgeableState:(MTLPurgeableState)s;
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)n options:(MTLResourceOptions)o;
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d;
@end
@class MTLFunctionConstantValues;
typedef NSUInteger MTLDispatchType;
enum { MTLDispatchTypeSerial=0,MTLPipelineOptionArgumentInfo=1,MTLPipelineOptionBufferTypeInfo=2 };
enum { MTLDataTypeNone=0,MTLDataTypeStruct=1,MTLDataTypeFloat=3,MTLDataTypeHalf=16,MTLDataTypeInt=29,MTLDataTypeUInt=33 };
typedef MTLComputePipelineReflection *__autoreleasing MTLAutoreleasedComputePipelineReflection;
@interface MTLFunctionDescriptor:NSObject
@property(copy) NSString *name,*specializedName;
@property NSUInteger options;
@property(copy) NSArray *binaryArchives;
@property(copy) MTLFunctionConstantValues *constantValues;
@end
@interface MTLComputePassDescriptor:NSObject
@property MTLDispatchType dispatchType;
@end
typedef NSUInteger MTLAttributeFormat;
enum { MTLAttributeFormatInvalid = 0 };
@interface MTLAttributeDescriptor : NSObject
@property MTLAttributeFormat format;
@end
@interface MTLAttributeDescriptorArray : NSObject
- (MTLAttributeDescriptor *)objectAtIndexedSubscript:(NSUInteger)i;
@end
@interface MTLStageInputOutputDescriptor : NSObject
@property (readonly) MTLAttributeDescriptorArray *attributes;
@end
@protocol MTLFunctionStitchingNode <NSObject>
@end
@protocol MTLFunctionStitchingAttribute <NSObject>
@end
@interface MTLFunctionStitchingAttributeAlwaysInline:NSObject<MTLFunctionStitchingAttribute>
@end
@interface MTLFunctionStitchingInputNode:NSObject<MTLFunctionStitchingNode>
@property NSUInteger argumentIndex;
@end
@interface MTLFunctionStitchingFunctionNode:NSObject<MTLFunctionStitchingNode>
@property(copy) NSString *name;
@property(copy) NSArray *arguments,*controlDependencies;
@end
@interface MTLFunctionStitchingGraph:NSObject
@property(copy) NSString *functionName;
@property(copy) NSArray *nodes,*attributes;
@property(copy) MTLFunctionStitchingFunctionNode *outputNode;
@end
@interface MTLStitchedLibraryDescriptor:NSObject
@property(copy) NSArray *functionGraphs,*functions;
@end
@interface MTLLinkedFunctions:NSObject
@property(copy) NSArray *functions;
@property(copy) NSArray *binaryFunctions;
@property(copy) NSArray *privateFunctions;
@property(copy) NSDictionary *groups;
@end
@interface MTLComputePipelineDescriptor:NSObject
@property(copy) MTLLinkedFunctions *linkedFunctions;
@property(strong) id<MTLFunction> computeFunction;
@property(copy) NSString *label;
@property(copy) NSArray *binaryArchives;
@property(strong) id stageInputDescriptor;
@property BOOL supportIndirectCommandBuffers,threadGroupSizeIsMultipleOfThreadExecutionWidth;
@property NSUInteger maxTotalThreadsPerThreadgroup;
@end
@interface MTLComputePipelineReflection:NSObject
@property(readonly) NSArray *arguments;
@end
@protocol MTLDevice <NSObject>
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d options:(MTLPipelineOption)o reflection:(MTLAutoreleasedComputePipelineReflection *)r error:(NSError **)err;
- (void)newComputePipelineStateWithFunction:(id<MTLFunction>)f options:(MTLPipelineOption)o completionHandler:(MTLNewComputePipelineStateWithReflectionCompletionHandler)done;
- (id<MTLEvent>)newEvent;
- (MTLSizeAndAlign)heapBufferSizeAndAlignWithLength:(NSUInteger)n options:(MTLResourceOptions)o;
- (MTLSizeAndAlign)heapTextureSizeAndAlignWithDescriptor:(MTLTextureDescriptor *)d;
@property(readonly) NSString *name;
@property(readonly) uint64_t registryID,recommendedMaxWorkingSetSize;
@property(readonly) NSUInteger maxBufferLength,currentAllocatedSize;
@property(readonly) MTLSize maxThreadsPerThreadgroup;
@property(readonly,getter=isLowPower) BOOL lowPower;
@property(readonly,getter=isRemovable) BOOL removable;
@property(readonly,getter=isHeadless) BOOL headless;
@property(readonly) BOOL hasUnifiedMemory;
- (BOOL)supportsFamily:(MTLGPUFamily)f;
- (BOOL)supportsFeatureSet:(MTLFeatureSet)f;
- (BOOL)supportsTextureSampleCount:(NSUInteger)n;
- (BOOL)supportsBCTextureCompression;
- (id<MTLCommandQueue>)newCommandQueue;
- (id<MTLCommandQueue>)newCommandQueueWithMaxCommandBufferCount:(NSUInteger)n;
- (id<MTLBuffer>)newBufferWithLength:(NSUInteger)n options:(MTLResourceOptions)o;
- (id<MTLBuffer>)newBufferWithBytes:(const void *)p length:(NSUInteger)n options:(MTLResourceOptions)o;
- (id<MTLBuffer>)newBufferWithBytesNoCopy:(void *)p length:(NSUInteger)n options:(MTLResourceOptions)o deallocator:(void (^)(void *,NSUInteger))d;
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d;
- (id<MTLSamplerState>)newSamplerStateWithDescriptor:(MTLSamplerDescriptor *)d;
- (id<MTLDepthStencilState>)newDepthStencilStateWithDescriptor:(MTLDepthStencilDescriptor *)d;
- (id<MTLLibrary>)newLibraryWithStitchedDescriptor:(MTLStitchedLibraryDescriptor *)d error:(NSError **)e;
- (id<MTLLibrary>)newLibraryWithData:(dispatch_data_t)data error:(NSError **)err;
- (id<MTLLibrary>)newLibraryWithURL:(NSURL *)url error:(NSError **)err;
- (id<MTLLibrary>)newLibraryWithFile:(NSString *)file error:(NSError **)err;
- (id<MTLLibrary>)newLibraryWithSource:(NSString *)s options:(MTLCompileOptions *)o error:(NSError **)err;
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d error:(NSError **)err;
- (id<MTLComputePipelineState>)newComputePipelineStateWithFunction:(id<MTLFunction>)f error:(NSError **)err;

- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d
    options:(MTLPipelineOption)o reflection:(MTLAutoreleasedRenderPipelineReflection *)r error:(NSError **)e;
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d error:(NSError **)e;
- (id<MTLComputePipelineState>)newComputePipelineStateWithFunction:(id<MTLFunction>)f options:(MTLPipelineOption)o
    reflection:(MTLAutoreleasedComputePipelineReflection *)r error:(NSError **)e;
- (id<MTLComputePipelineState>)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d options:(MTLPipelineOption)o
    reflection:(MTLAutoreleasedComputePipelineReflection *)r error:(NSError **)e;
- (void)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d completionHandler:(MTLNewRenderPipelineStateCompletionHandler)done;
- (void)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d options:(MTLPipelineOption)o
    completionHandler:(MTLNewRenderPipelineStateWithReflectionCompletionHandler)done;
- (void)newComputePipelineStateWithFunction:(id<MTLFunction>)f completionHandler:(MTLNewComputePipelineStateCompletionHandler)done;
- (void)newComputePipelineStateWithFunction:(id<MTLFunction>)f options:(MTLPipelineOption)o
    completionHandler:(MTLNewComputePipelineStateWithReflectionCompletionHandler)done;
- (void)newComputePipelineStateWithDescriptor:(MTLComputePipelineDescriptor *)d options:(MTLPipelineOption)o
    completionHandler:(MTLNewComputePipelineStateWithReflectionCompletionHandler)done;
- (id<MTLFence>)newFence;
- (id<MTLSharedEvent>)newSharedEvent;
- (id<MTLHeap>)newHeapWithDescriptor:(MTLHeapDescriptor *)d;
- (id<MTLTexture>)newTextureWithDescriptor:(MTLTextureDescriptor *)d iosurface:(IOSurfaceRef)s plane:(NSUInteger)p;
@end
id<MTLDevice> MTLCreateSystemDefaultDevice(void);
NSArray<id<MTLDevice>> *MTLCopyAllDevices(void);
@protocol MTLResource <NSObject>
@property(readonly) id<MTLHeap> heap;
- (void)makeAliasable;
- (BOOL)isAliasable;
@property(readonly) id<MTLDevice> device;
@property(copy) NSString *label;
@property(readonly) MTLStorageMode storageMode;
@property(readonly) MTLCPUCacheMode cpuCacheMode;
@property(readonly) MTLResourceOptions resourceOptions;
@property(readonly) MTLHazardTrackingMode hazardTrackingMode;
@property(readonly) NSUInteger allocatedSize;
@end
@protocol MTLBuffer <MTLResource>
@property(readonly) NSUInteger length;
- (void *)contents;
- (void)didModifyRange:(NSRange)r;
@end
@protocol MTLTexture <MTLResource>
@property(readonly) MTLTextureType textureType;
@property(readonly) MTLPixelFormat pixelFormat;
@property(readonly) MTLTextureUsage usage;
@property(readonly) NSUInteger width,height,depth,mipmapLevelCount,arrayLength,sampleCount;
@property(readonly,getter=isFramebufferOnly) BOOL framebufferOnly;
- (void)replaceRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m slice:(NSUInteger)s withBytes:(const void *)p
    bytesPerRow:(NSUInteger)n bytesPerImage:(NSUInteger)b;
- (void)replaceRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m withBytes:(const void *)p bytesPerRow:(NSUInteger)b;
- (void)getBytes:(void *)p bytesPerRow:(NSUInteger)b fromRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m;

- (void)getBytes:(void *)p bytesPerRow:(NSUInteger)n bytesPerImage:(NSUInteger)b
    fromRegion:(MTLRegion)r mipmapLevel:(NSUInteger)m slice:(NSUInteger)s;
@property(readonly) IOSurfaceRef iosurface;
@property(readonly) NSUInteger iosurfacePlane;
@property(readonly) id<MTLTexture> parentTexture;
- (id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)f;
- (id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)f textureType:(MTLTextureType)t
    levels:(NSRange)l slices:(NSRange)s;
- (id<MTLTexture>)newTextureViewWithPixelFormat:(MTLPixelFormat)f textureType:(MTLTextureType)t
    levels:(NSRange)l slices:(NSRange)s swizzle:(MTLTextureSwizzleChannels)w;
@end
@protocol MTLLibrary <NSObject>
- (id<MTLFunction>)newFunctionWithDescriptor:(MTLFunctionDescriptor *)d error:(NSError **)err;
@property(readonly) id<MTLDevice> device;
@property(copy) NSString *label;
@property(readonly) NSArray<NSString *> *functionNames;
- (id<MTLFunction>)newFunctionWithName:(NSString *)s;
@end
@protocol MTLFunction <NSObject>
@property(readonly) id<MTLDevice> device;
@property(readonly) NSString *name;
@property(copy) NSString *label;
@property(readonly) MTLFunctionType functionType;
@end
@protocol MTLSamplerState <NSObject>
@property(readonly) id<MTLDevice> device;
@property(readonly) NSString *label;
@end
@protocol MTLDepthStencilState <NSObject>
@property(readonly) id<MTLDevice> device;
@property(readonly) NSString *label;
@end
@protocol MTLRenderPipelineState <NSObject>
@property(readonly) id<MTLDevice> device;
@property(readonly) NSString *label;
@end
@protocol MTLComputePipelineState <NSObject>
@property(readonly) NSUInteger maxTotalThreadsPerThreadgroup,threadExecutionWidth,staticThreadgroupMemoryLength;
@property(readonly) id<MTLDevice> device;
@property(readonly) NSString *label;
@end
@protocol MTLDrawable <NSObject>
- (void)present;
- (void)presentAtTime:(double)t;
- (void)presentAfterMinimumDuration:(double)t;
@property(readonly) double presentedTime;
@property(readonly) NSUInteger drawableID;
@end
typedef void (^MTLDrawablePresentedHandler)(id<MTLDrawable>);
@protocol MTLCommandQueue <NSObject>
@property(readonly) id<MTLDevice> device;
@property(copy) NSString *label;
- (id<MTLCommandBuffer>)commandBuffer;
- (id<MTLCommandBuffer>)commandBufferWithUnretainedReferences;
@end
@protocol MTLCommandBuffer <NSObject>
@property(readonly) id<MTLDevice> device;
@property(readonly) id<MTLCommandQueue> commandQueue;
@property(readonly) BOOL retainedReferences;
@property(readonly) MTLCommandBufferStatus status;
@property(readonly) NSError *error;
@property(copy) NSString *label;
- (void)enqueue;
@property(readonly) double GPUStartTime,GPUEndTime;
- (void)encodeSignalEvent:(id<MTLEvent>)e value:(uint64_t)v;
- (void)encodeWaitForEvent:(id<MTLEvent>)e value:(uint64_t)v;
- (void)pushDebugGroup:(NSString *)s;
- (void)popDebugGroup;
- (void)commit;
- (void)waitUntilCompleted;
- (void)waitUntilScheduled;
- (void)addCompletedHandler:(MTLCommandBufferHandler)block;
- (void)addScheduledHandler:(MTLCommandBufferHandler)block;
- (id<MTLRenderCommandEncoder>)renderCommandEncoderWithDescriptor:(MTLRenderPassDescriptor *)d;
- (id<MTLComputeCommandEncoder>)computeCommandEncoder;
- (id<MTLBlitCommandEncoder>)blitCommandEncoder;
- (void)presentDrawable:(id<MTLDrawable>)d;
@end
@protocol MTLCommandEncoder <NSObject>
- (void)pushDebugGroup:(NSString *)s;
- (void)popDebugGroup;
@property(readonly) id<MTLDevice> device;
@property(copy) NSString *label;
- (void)endEncoding;
@end
@protocol MTLRenderCommandEncoder <MTLCommandEncoder>
- (void)setColorStoreAction:(MTLStoreAction)a atIndex:(NSUInteger)i;
- (void)setStencilReferenceValue:(uint32_t)v;
- (void)setVisibilityResultMode:(MTLVisibilityResultMode)m offset:(NSUInteger)o;
- (void)setDepthStoreAction:(MTLStoreAction)a;
- (void)setBlendColorRed:(float)r green:(float)g blue:(float)b alpha:(float)a;
- (void)updateFence:(id<MTLFence>)f afterStages:(MTLRenderStages)s;
- (void)waitForFence:(id<MTLFence>)f beforeStages:(MTLRenderStages)s;
- (void)setRenderPipelineState:(id<MTLRenderPipelineState>)s;
- (void)setDepthStencilState:(id<MTLDepthStencilState>)s;
- (void)setViewport:(MTLViewport)v;
- (void)setScissorRect:(MTLScissorRect)r;
- (void)setCullMode:(MTLCullMode)m;
- (void)setFrontFacingWinding:(MTLWinding)m;
- (void)setTriangleFillMode:(MTLTriangleFillMode)m;
- (void)setVertexBuffer:(id<MTLBuffer>)b offset:(NSUInteger)o atIndex:(NSUInteger)i;
- (void)setVertexBytes:(const void *)p length:(NSUInteger)n atIndex:(NSUInteger)i;
- (void)setVertexTexture:(id<MTLTexture>)t atIndex:(NSUInteger)i;
- (void)setVertexSamplerState:(id<MTLSamplerState>)s atIndex:(NSUInteger)i;
- (void)setVertexBuffers:(const id<MTLBuffer> [])b offsets:(const NSUInteger [])o withRange:(NSRange)r;
- (void)setVertexTextures:(const id<MTLTexture> [])t withRange:(NSRange)r;
- (void)setVertexSamplerStates:(const id<MTLSamplerState> [])s withRange:(NSRange)r;
- (void)setFragmentBuffer:(id<MTLBuffer>)b offset:(NSUInteger)o atIndex:(NSUInteger)i;
- (void)setFragmentBytes:(const void *)p length:(NSUInteger)n atIndex:(NSUInteger)i;
- (void)setFragmentTexture:(id<MTLTexture>)t atIndex:(NSUInteger)i;
- (void)setFragmentSamplerState:(id<MTLSamplerState>)s atIndex:(NSUInteger)i;
- (void)setFragmentBuffers:(const id<MTLBuffer> [])b offsets:(const NSUInteger [])o withRange:(NSRange)r;
- (void)setFragmentTextures:(const id<MTLTexture> [])t withRange:(NSRange)r;
- (void)setFragmentSamplerStates:(const id<MTLSamplerState> [])s withRange:(NSRange)r;
- (void)drawPrimitives:(MTLPrimitiveType)p vertexStart:(NSUInteger)v vertexCount:(NSUInteger)n;
- (void)drawPrimitives:(MTLPrimitiveType)p vertexStart:(NSUInteger)v vertexCount:(NSUInteger)n instanceCount:(NSUInteger)c;
- (void)drawPrimitives:(MTLPrimitiveType)p vertexStart:(NSUInteger)v vertexCount:(NSUInteger)n instanceCount:(NSUInteger)c baseInstance:(NSUInteger)b;
- (void)drawIndexedPrimitives:(MTLPrimitiveType)p indexCount:(NSUInteger)n indexType:(MTLIndexType)t indexBuffer:(id<MTLBuffer>)b indexBufferOffset:(NSUInteger)o;
- (void)drawIndexedPrimitives:(MTLPrimitiveType)p indexCount:(NSUInteger)n indexType:(MTLIndexType)t indexBuffer:(id<MTLBuffer>)b indexBufferOffset:(NSUInteger)o instanceCount:(NSUInteger)c;
- (void)drawIndexedPrimitives:(MTLPrimitiveType)p indexCount:(NSUInteger)n indexType:(MTLIndexType)t indexBuffer:(id<MTLBuffer>)b indexBufferOffset:(NSUInteger)o instanceCount:(NSUInteger)c baseVertex:(NSInteger)v baseInstance:(NSUInteger)i;

- (void)setViewports:(const MTLViewport *)v count:(NSUInteger)n;
- (void)setScissorRects:(const MTLScissorRect *)s count:(NSUInteger)n;
@end
@protocol MTLBlitCommandEncoder <MTLCommandEncoder>
- (void)generateMipmapsForTexture:(id<MTLTexture>)t;
- (void)synchronizeTexture:(id<MTLTexture>)t slice:(NSUInteger)s level:(NSUInteger)l;
- (void)updateFence:(id<MTLFence>)f;
- (void)waitForFence:(id<MTLFence>)f;
- (void)copyFromTexture:(id<MTLTexture>)src sourceSlice:(NSUInteger)ss sourceLevel:(NSUInteger)sl sourceOrigin:(MTLOrigin)o
     sourceSize:(MTLSize)n toTexture:(id<MTLTexture>)dst destinationSlice:(NSUInteger)ds destinationLevel:(NSUInteger)dl destinationOrigin:(MTLOrigin)d;
- (void)copyFromBuffer:(id<MTLBuffer>)b sourceOffset:(NSUInteger)off sourceBytesPerRow:(NSUInteger)row sourceBytesPerImage:(NSUInteger)pitch
     sourceSize:(MTLSize)n toTexture:(id<MTLTexture>)t destinationSlice:(NSUInteger)s destinationLevel:(NSUInteger)l destinationOrigin:(MTLOrigin)o;
- (void)copyFromTexture:(id<MTLTexture>)t sourceSlice:(NSUInteger)s sourceLevel:(NSUInteger)l sourceOrigin:(MTLOrigin)o sourceSize:(MTLSize)n
     toBuffer:(id<MTLBuffer>)b destinationOffset:(NSUInteger)off destinationBytesPerRow:(NSUInteger)row destinationBytesPerImage:(NSUInteger)pitch;
- (void)copyFromBuffer:(id<MTLBuffer>)b sourceOffset:(NSUInteger)off sourceBytesPerRow:(NSUInteger)row
        sourceBytesPerImage:(NSUInteger)pitch sourceSize:(MTLSize)n toTexture:(id<MTLTexture>)t
        destinationSlice:(NSUInteger)s destinationLevel:(NSUInteger)l destinationOrigin:(MTLOrigin)o options:(MTLBlitOption)opts;
- (void)copyFromTexture:(id<MTLTexture>)t sourceSlice:(NSUInteger)s sourceLevel:(NSUInteger)l sourceOrigin:(MTLOrigin)o
        sourceSize:(MTLSize)n toBuffer:(id<MTLBuffer>)b destinationOffset:(NSUInteger)off destinationBytesPerRow:(NSUInteger)row
        destinationBytesPerImage:(NSUInteger)pitch options:(MTLBlitOption)opts;
- (void)copyFromBuffer:(id<MTLBuffer>)src sourceOffset:(NSUInteger)o toBuffer:(id<MTLBuffer>)dst destinationOffset:(NSUInteger)d size:(NSUInteger)n;
- (void)copyFromTexture:(id<MTLTexture>)src toTexture:(id<MTLTexture>)dst;
- (void)fillBuffer:(id<MTLBuffer>)b range:(NSRange)r value:(uint8_t)v;
- (void)synchronizeResource:(id<MTLResource>)r;

- (void)copyFromTexture:(id<MTLTexture>)a sourceSlice:(NSUInteger)s sourceLevel:(NSUInteger)l
    toTexture:(id<MTLTexture>)b destinationSlice:(NSUInteger)d destinationLevel:(NSUInteger)i
    sliceCount:(NSUInteger)n levelCount:(NSUInteger)m;
@end

@protocol MTLComputeCommandEncoder <MTLCommandEncoder>
- (void)setTexture:(id<MTLTexture>)t atIndex:(NSUInteger)i;
- (void)setSamplerState:(id<MTLSamplerState>)s atIndex:(NSUInteger)i;
- (void)setBytes:(const void *)p length:(NSUInteger)n atIndex:(NSUInteger)i;
- (void)setBufferOffset:(NSUInteger)o atIndex:(NSUInteger)i;
- (void)setThreadgroupMemoryLength:(NSUInteger)n atIndex:(NSUInteger)i;
- (void)memoryBarrierWithScope:(MTLBarrierScope)s;
- (void)updateFence:(id<MTLFence>)f;
- (void)waitForFence:(id<MTLFence>)f;
- (void)dispatchThreadgroupsWithIndirectBuffer:(id<MTLBuffer>)b indirectBufferOffset:(NSUInteger)o threadsPerThreadgroup:(MTLSize)l;
- (void)setBuffer:(id<MTLBuffer>)buffer offset:(NSUInteger)offset atIndex:(NSUInteger)index;
- (void)setComputePipelineState:(id<MTLComputePipelineState>)state;
- (void)dispatchThreadgroups:(MTLSize)groups threadsPerThreadgroup:(MTLSize)size;
- (void)dispatchThreads:(MTLSize)grid threadsPerThreadgroup:(MTLSize)size;
@end
@interface MTLCommandBufferDescriptor : NSObject
@property BOOL retainedReferences;
@end
