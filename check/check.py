"""2026-12-27. Inspect Mach-O imports independently of the layer's dispatch table.

No SDK on the host. Stand-ins are for compile checks only, never linked.
Run after the Vulkan cross build and after packaging translator/libtvk_m2v.a.
"""
import os
from pathlib import Path
import re
import subprocess
import tempfile

here = Path(__file__).resolve().parent
root = here.parent
tools = Path(os.environ.get('CLANG_BIN', 'C:/Program Files/LLVM/bin'))
driver = root / 'vulkan/build-tools/audit'
library = root / 'translator/libtvk_m2v.a'
cc = tools / 'clang.exe'
nm = tools / 'llvm-nm.exe'
flags = '-target x86_64-apple-macos12 -march=core2 -std=gnu11 -O1 -ffreestanding -fobjc-arc -fblocks -DTVK_CHECK -Wall -Werror -Wno-unused-function'.split()
if os.environ.get('TVK_PRESSURE') == '1':
    flags.append('-DTVK_PRESSURE')
flags += ['-I'+str(root/p) for p in ['check/sdk','vulkan/build-tools/standins','vulkan/mesa/include',
                                     'translator/crates/tvk-m2v','metal',
                                     'vulkan/driver','vulkan/big']]

# Explicit symbols only. Standard C stream names and mach_task_self are
# simplifications in the declaration stubs (see README).
runtime = set("""
___bzero ___CFConstantStringClassReference ___objc_personality_v0 ___stack_chk_fail
___stack_chk_guard __Block_object_assign __Block_object_dispose __NSConcreteStackBlock
__NSConcreteGlobalBlock __Unwind_Resume __objc_empty_cache _objc_alloc _objc_alloc_init
_objc_autoreleasePoolPop _objc_autoreleasePoolPush _objc_autoreleaseReturnValue
_objc_msgSend _objc_msgSendSuper2 _objc_msgSend_stret _objc_release _objc_retain
_objc_retainAutoreleasedReturnValue _objc_getProperty _objc_setProperty_atomic_copy _objc_setProperty_nonatomic_copy _objc_setProperty_nonatomic
_objc_storeStrong _objc_retainBlock _objc_opt_new
_objc_opt_class _objc_opt_isKindOfClass _objc_sync_enter _objc_sync_exit _objc_enumerationMutation
_objc_loadWeakRetained _objc_storeWeak _objc_destroyWeak _objc_copyWeak _objc_initWeak
_class_copyProtocolList _protocol_getMethodDescription _protocol_copyProtocolList
_NSLog _NSStringFromSelector _NSStringFromClass _NSLocalizedDescriptionKey _NSDefaultRunLoopMode
_os_unfair_lock_lock _os_unfair_lock_unlock _dispatch_once _dispatch_sync _dispatch_async _dispatch_get_main_queue _dispatch_data_create_map
_dispatch_data_get_size _dispatch_get_global_queue _dispatch_data_create
_CACurrentMediaTime _CGColorSpaceCreateDeviceRGB _CGColorSpaceRelease _CGDataProviderCreateWithCFData
_CGDataProviderRelease _CGImageCreate _CGImageRelease _CGBitmapContextCreate _CGBitmapContextCreateImage
_CGContextRelease _MTLCreateSystemDefaultDevice _MTLCopyAllDevices
_CC_SHA256 _CC_SHA256_Init _CC_SHA256_Update _CC_SHA256_Final _close _read _write _open _openat
_mkdir _getpid _fstat _renameat _unlinkat
_abs _calloc _cos _cosf _fabs _fclose _fflush _floor _fmax _fmin _fopen _fprintf _free _fwrite
_geteuid _mach_task_self _memcmp _memcpy _memset _printf _sin _sinf _stderr _stdout _strcmp
_atexit _getenv _setenv _strtod _strtol _task_info _usleep _dlopen _dlsym _dladdr _malloc _strlen _snprintf _strncmp ___NSArray0__struct _objc_retainAutorelease _objc_retainAutoreleaseReturnValue _objc_unsafeClaimAutoreleasedReturnValue _posix_memalign _puts
""".split())
runtime.update('_OBJC_CLASS_$_'+name for name in """
CALayer CATransaction MTLDepthStencilDescriptor MTLRenderPassDescriptor MTLRenderPipelineDescriptor
MTLSamplerDescriptor MTLTextureDescriptor MTLVertexDescriptor NSApplication NSDate NSURL NSView NSWindow
NSObject NSString NSArray NSMutableArray NSDictionary NSNumber NSError NSMethodSignature NSData NSMutableData
NSThread NSMutableSet NSHashTable NSJSONSerialization MTLFunctionDescriptor MTLComputePipelineDescriptor
""".split())
runtime.update('_OBJC_METACLASS_$_'+name for name in ['NSObject','CALayer'])


def symbols(directory, files, undefined=False):
    out = subprocess.run([nm, '-g', '-u' if undefined else '-U', *files], cwd=directory,
                         capture_output=True, check=True, text=True, timeout=90).stdout
    return set(re.findall(r'^(?:\w+ \w )?(_\S+)$',out,re.M))


def require(required, provided, what):
    if required - provided:
        raise RuntimeError(f'{what}: {sorted(required - provided)}')


def vulkan(obj):
    # Require NUL-terminated procedure names from compiled code, not a source
    # regex over X-macros. String merging can fold a suffix into another name.
    names = {n.decode() for n in re.findall(rb'vk([A-Z]\w+)\0',obj.read_bytes())}
    require({'CreateInstance','CreateDevice','CreateGraphicsPipelines','CreateComputePipelines','CmdDispatch','CmdDispatchIndirect','CmdDraw',
             'CmdDrawIndexed','QueueSubmit','GetDeviceProcAddr',
             'CreateFence','DestroyFence','WaitForFences','GetFenceStatus'},names,'expected calls absent')
    if names & {'QueueWaitIdle','DeviceWaitIdle'}:
        raise RuntimeError('Metal must retire individual fences')
    defined = symbols(driver, sorted(p.name for p in driver.glob('*.o')))
    require({'_vk_icdGetInstanceProcAddr'},defined,'ICD loader missing')
    implementations = {s.split('_',2)[2] for s in defined if s.startswith('_tvk_')}
    implementations.update(s[len('_vk_common_'):] for s in defined if s.startswith('_vk_common_'))
    require(names,implementations,'no cross-compiled Vulkan implementation')
    print(len(names),'Vulkan procedures backed by driver or Mesa code')


def null_resettable():
    """A nil test of these is always true, so every depth state was refused (2026-12-27)."""
    text = (root/'metal/TVKMetal.m').read_text()
    for name in ('frontFaceStencil','backFaceStencil'):
        uses = len(re.findall(r'\bd\.'+name+r'\b',text))
        judged = len(re.findall(r'stencilUsed\(d\.'+name+r'\)',text))
        if uses != judged:
            raise RuntimeError(f'{name} is null_resettable: judge its contents, not its presence')


def selectors(tmp):
    # Method *implementations*, not protocol metadata or selector references.
    data = subprocess.check_output([nm,'-U',tmp/'TVKMetal.o'],text=True)
    methods = set(re.findall(r' t -\[\w+ (\w[:\w]*)\]',data))
    public = set("""
    newFunctionWithDescriptor:error: computeCommandEncoder setComputePipelineState:
    newComputePipelineStateWithDescriptor:options:reflection:error: newComputePipelineStateWithFunction:error:
    newComputePipelineStateWithFunction:options:completionHandler: setBuffer:offset:atIndex:
    setTexture:atIndex: setSamplerState:atIndex: setBytes:length:atIndex: setBufferOffset:atIndex: setThreadgroupMemoryLength:atIndex:
    dispatchThreadgroups:threadsPerThreadgroup: dispatchThreads:threadsPerThreadgroup:
    dispatchThreadgroupsWithIndirectBuffer:indirectBufferOffset:threadsPerThreadgroup:
    memoryBarrierWithScope: pushDebugGroup: popDebugGroup threadExecutionWidth staticThreadgroupMemoryLength
    newCommandQueue name contents length commandBuffer blitCommandEncoder endEncoding
    copyFromBuffer:sourceOffset:toBuffer:destinationOffset:size: status addCompletedHandler:
    newBufferWithBytes:length:options: commit waitUntilCompleted error pixelFormat
    newSamplerStateWithDescriptor: replaceRegion:mipmapLevel:withBytes:bytesPerRow:
    renderCommandEncoderWithDescriptor: setRenderPipelineState: setViewport: setScissorRect:
    setVertexBuffer:offset:atIndex: setFragmentTexture:atIndex: setFragmentSamplerState:atIndex:
    drawPrimitives:vertexStart:vertexCount: getBytes:bytesPerRow:fromRegion:mipmapLevel:
    newTextureWithDescriptor: newRenderPipelineStateWithDescriptor:error: newLibraryWithURL:error:
    newFunctionWithName: newDepthStencilStateWithDescriptor: setVertexBytes:length:atIndex:
    setDepthStencilState: drawIndexedPrimitives:indexCount:indexType:indexBuffer:indexBufferOffset:
    addScheduledHandler: waitUntilScheduled newCommandQueueWithMaxCommandBufferCount:
    presentDrawable: nextDrawable newTextureWithDescriptor:iosurface:plane: iosurface iosurfacePlane parentTexture
    heapBufferSizeAndAlignWithLength:options: heapTextureSizeAndAlignWithDescriptor: usedSize makeAliasable
    isAliasable maxAvailableSizeWithAlignment: setPurgeableState: newEvent newSharedEventHandle
    encodeSignalEvent:value: encodeWaitForEvent:value: notifyListener:atValue:block: signaledValue setSignaledValue:
    updateFence: waitForFence: enqueue commandBufferWithUnretainedReferences GPUStartTime GPUEndTime
    setColorStoreAction:atIndex: setTriangleFillMode: setBlendColorRed:green:blue:alpha:
    setFragmentBytes:length:atIndex: setVertexBuffers:offsets:withRange: setFragmentBuffers:offsets:withRange:
    setFragmentTextures:withRange: setFragmentSamplerStates:withRange: generateMipmapsForTexture:
    drawPrimitives:vertexStart:vertexCount:instanceCount:baseInstance:
    drawIndexedPrimitives:indexCount:indexType:indexBuffer:indexBufferOffset:instanceCount:baseVertex:baseInstance:
    synchronizeResource: synchronizeTexture:slice:level: fillBuffer:range:value:
    newSharedEvent newFence newHeapWithDescriptor: setViewports:count: setScissorRects:count:
    """.split())
    calls = set()
    for client in ['tests','demo','surface']:
        raw = subprocess.check_output([tools/'llvm-objdump.exe','--macho','--section=__TEXT,__objc_methname',
                                       tmp/(client+'.o')],text=True)
        calls.update(re.findall(r'^[0-9a-f]+ +([\w:]+)$',raw,re.M))
    require(public,calls,'probe/demo coverage gap')
    require(public | {'newLibraryWithData:error:', 'newLibraryWithSource:options:error:',
                      'drawPrimitives:vertexStart:vertexCount:instanceCount:',
                      'drawIndexedPrimitives:indexCount:indexType:indexBuffer:indexBufferOffset:instanceCount:',
                      'methodSignatureForSelector:', 'forwardInvocation:'},
            methods,'missing Objective-C implementation')
    print(len(public),'probe and demo selectors present as method bodies')


def main():
    with tempfile.TemporaryDirectory(dir=here) as directory:
        tmp = Path(directory)
        native = tmp/'flight.exe'
        env = dict(os.environ,TMP=directory,TEMP=directory)
        subprocess.run([cc,'-std=c11','-Wall','-Werror','-O2','-I'+str(root/'metal'),
                        '-I'+str(root/'vulkan/mesa/include'),here/'native/flight.c','-o',native],
                       cwd=tmp,env=env,check=True,timeout=60)
        subprocess.run([native],cwd=tmp,env=env,check=True,timeout=15)
        imports, exports = {}, {}
        # descriptors.m needs Apple's real classes; build-on-mac.sh compiles and runs it.
        sources = sorted(p for p in (root/'metal').rglob('*.m') if p.name != 'descriptors.m'
                         and 'darling' not in p.parts)  # copied pieces, not wired in yet
        for src in sources:
            obj = tmp/(src.stem+'.o')
            subprocess.run([cc,*flags,'-c',src,'-o',obj],check=True,timeout=60,
                           env=dict(os.environ,TMP=directory,TEMP=directory))
            imports[src.stem] = symbols(tmp,[obj],True)
            exports[src.stem] = symbols(tmp,[obj])
            print(src.relative_to(root),'compiled,',len(imports[src.stem]),'imports',flush=True)
        require({'TVKMetal','Insert','tests','demo','surface'},set(imports),'missing source')
        selectors(tmp)
        null_resettable()
        vulkan(tmp/'TVKMetal.o')
        rust = symbols(root,[library])
        require({'_tvk_m2v_'+n for n in 'abi open count function close render render_targets compute output free'.split()},
                rust,'missing Rust bridge export')
        api = {'_TVKMetalCreateDevice','_TVKMetalCreateLayer'}
        require(api,exports['TVKMetal'],'missing layer export')
        require({'_TVKMetalCreateDevice'},imports['tests'],'test bypassed factory')
        require({'_MTLCreateSystemDefaultDevice'},imports['demo'],'demo bypassed public API')
        require({'_MTLCreateSystemDefaultDevice','_MTLCopyAllDevices','_TVKMetalCreateDevice'},
                imports['Insert'],'missing interposer references')
        if b'__interpose' not in (tmp/'Insert.o').read_bytes():
            raise RuntimeError('missing interpose section')
        for name,refs in imports.items():
            allowed = runtime.copy()
            if name == 'TVKMetal':
                if os.environ.get('TVK_PRESSURE') == '1':
                    allowed.add('__tlv_bootstrap')  # worker recursion guard
                if (root/'metal/GLBridge.inc').exists():  # Apple's OpenGL, GPL file, absent from the public copy
                    allowed.update({'_objc_autorelease','_OBJC_CLASS_$_NSLock','_dlerror','_dlopen','_dlsym','_sel_registerName',
                        '_objc_setAssociatedObject','_objc_getAssociatedObject','_OBJC_CLASS_$_NSMutableData'})
                else:
                    allowed.update({'_OBJC_CLASS_$_NSLock','_objc_getAssociatedObject'})
                allowed.update({'___NSDictionary0__struct','_flock','_futimens','_fsync','___error'})
                allowed.update({'_sysctlbyname','_getprogname','_strstr','_OBJC_CLASS_$_MTLLinkedFunctions',
                    '_OBJC_CLASS_$_MTLFunctionStitchingInputNode','_OBJC_CLASS_$_MTLFunctionStitchingFunctionNode',
                    '_OBJC_CLASS_$_MTLFunctionStitchingAttributeAlwaysInline','_OBJC_CLASS_$_MTLFunctionStitchingGraph','_OBJC_CLASS_$_NSMutableDictionary'})
                allowed.update({'_OBJC_CLASS_$_NSCondition','_dispatch_queue_create','_dispatch_queue_attr_make_with_qos_class','_access'})
                allowed.update("""
                    _IOSurfaceGetWidth _IOSurfaceGetHeight _IOSurfaceGetPlaneCount
                    _IOSurfaceGetBytesPerElement _IOSurfaceGetPixelFormat _IOSurfaceGetAllocSize
                    _IOSurfaceGetBytesPerRow _IOSurfaceGetElementHeight _IOSurfaceGetElementWidth
                    _IOSurfaceGetID _IOSurfaceLock _IOSurfaceUnlock _IOSurfaceGetBaseAddress _IOSurfaceGetBaseAddressOfPlane _IOSurfaceGetBytesPerElementOfPlane _IOSurfaceGetBytesPerRowOfPlane _IOSurfaceGetElementHeightOfPlane _IOSurfaceGetElementWidthOfPlane _IOSurfaceGetHeightOfPlane _IOSurfaceGetWidthOfPlane _IOSurfaceGetSeed _CFRetain _CFRelease _dispatch_after _dispatch_time _CFBridgingRelease _IOObjectRelease _IORegistryEntryCreateCFProperty _IOServiceGetMatchingService _IOServiceMatching
                """.split())
                allowed.update(s for s in rust if s.startswith('_tvk_m2v_'))
                allowed.update({'_tvk_layer_open','_tvk_layer_close','_tvk_layer_publish'})
            elif name == 'demo':
                allowed.update(exports['surface'])
            else:
                if name == 'tests':
                    allowed.update("""
                        _dispatch_semaphore_create _dispatch_semaphore_signal _dispatch_semaphore_wait
                        _dispatch_time _OBJC_CLASS_$_NSConstantIntegerNumber _OBJC_CLASS_$_MTLHeapDescriptor _OBJC_CLASS_$_MTLSharedEventListener
                        _CFRelease _IOSurfaceCreate _IOSurfaceLock _IOSurfaceUnlock _IOSurfaceGetBaseAddress _IOSurfaceGetBaseAddressOfPlane _IOSurfaceGetBytesPerRowOfPlane _IOSurfaceGetPlaneCount _OBJC_CLASS_$_NSConstantDictionary
                        _IOSurfaceGetBytesPerRow _kIOSurfaceWidth _kIOSurfaceHeight _kIOSurfaceBytesPerElement
                        _kIOSurfaceBytesPerRow _kIOSurfacePixelFormat
                    """.split())
                if name == 'chip_review': # turns the display off and on, with a limit on its own run
                    allowed.update({'_alarm','_sleep','_system'})
                allowed.update(api)
            require(refs,allowed,name+' unexpected public imports or unresolved symbols')
        print('Mach-O imports passed. Apple SDK link, runtime and GPU not exercised.')


if __name__ == '__main__':
    main()
