/* STAND-IN for Darwin <IOSurface/IOSurface.h>, only what raw/raw.c uses. */
#pragma once
#include <CoreFoundation/CoreFoundation.h>
typedef struct __IOSurface *IOSurfaceRef;
extern const CFStringRef kIOSurfaceWidth, kIOSurfaceHeight, kIOSurfaceBytesPerElement;
extern const CFStringRef kIOSurfaceBytesPerRow, kIOSurfaceAllocSize, kIOSurfacePixelFormat;
enum { kIOSurfaceLockReadOnly = 1 };
IOSurfaceRef IOSurfaceCreate(CFDictionaryRef);
int IOSurfaceLock(IOSurfaceRef, unsigned, unsigned *);
int IOSurfaceUnlock(IOSurfaceRef, unsigned, unsigned *);
void *IOSurfaceGetBaseAddress(IOSurfaceRef);
size_t IOSurfaceGetAllocSize(IOSurfaceRef);
