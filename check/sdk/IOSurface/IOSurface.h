// SPDX-License-Identifier: MIT
// Declaration-only supplement for the project's Windows syntax harness.
// No ABI values here are used at runtime.
#pragma once
#import <Foundation/Foundation.h>
typedef struct Surface *IOSurfaceRef;
typedef unsigned IOSurfaceLockOptions;
enum { kIOSurfaceLockReadOnly=1 };
typedef const void *CFDictionaryRef;
extern const void *kIOSurfaceWidth,*kIOSurfaceHeight,*kIOSurfaceBytesPerElement,
    *kIOSurfaceBytesPerRow,*kIOSurfacePixelFormat;
void CFRelease(const void *);
const void *CFRetain(const void *);
IOSurfaceRef IOSurfaceCreate(CFDictionaryRef);
int IOSurfaceLock(IOSurfaceRef,unsigned,uint32_t *);
int IOSurfaceUnlock(IOSurfaceRef,unsigned,uint32_t *);
void *IOSurfaceGetBaseAddress(IOSurfaceRef);
size_t IOSurfaceGetWidth(IOSurfaceRef);
size_t IOSurfaceGetHeight(IOSurfaceRef);
size_t IOSurfaceGetElementWidth(IOSurfaceRef);
size_t IOSurfaceGetElementHeight(IOSurfaceRef);
size_t IOSurfaceGetBytesPerElement(IOSurfaceRef);
size_t IOSurfaceGetBytesPerRow(IOSurfaceRef);
size_t IOSurfaceGetPlaneCount(IOSurfaceRef);
size_t IOSurfaceGetAllocSize(IOSurfaceRef);
uint32_t IOSurfaceGetSeed(IOSurfaceRef);
void *IOSurfaceGetBaseAddressOfPlane(IOSurfaceRef,size_t);
size_t IOSurfaceGetWidthOfPlane(IOSurfaceRef,size_t);
size_t IOSurfaceGetHeightOfPlane(IOSurfaceRef,size_t);
size_t IOSurfaceGetElementWidthOfPlane(IOSurfaceRef,size_t);
size_t IOSurfaceGetElementHeightOfPlane(IOSurfaceRef,size_t);
size_t IOSurfaceGetBytesPerElementOfPlane(IOSurfaceRef,size_t);
size_t IOSurfaceGetBytesPerRowOfPlane(IOSurfaceRef,size_t);
uint32_t IOSurfaceGetPixelFormat(IOSurfaceRef);
uint32_t IOSurfaceGetID(IOSurfaceRef);
