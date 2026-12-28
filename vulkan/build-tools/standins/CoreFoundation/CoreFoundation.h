/* STAND-IN for Darwin <CoreFoundation/CoreFoundation.h>.
 * Only the slice the backend uses, with the documented CF opaque types. */
#ifndef _WB_COREFOUNDATION_H_
#define _WB_COREFOUNDATION_H_
#include <stddef.h>
#include <stdint.h>
typedef unsigned long CFTypeID;
typedef long CFIndex;
typedef unsigned long CFOptionFlags;
typedef unsigned char Boolean;
typedef const void *CFTypeRef;
typedef const struct __CFString *CFStringRef;
typedef struct __CFString *CFMutableStringRef;
typedef const struct __CFData *CFDataRef;
typedef const struct __CFDictionary *CFDictionaryRef;
typedef struct __CFDictionary *CFMutableDictionaryRef;
typedef const struct __CFAllocator *CFAllocatorRef;
extern const CFAllocatorRef kCFAllocatorDefault;
CFTypeID CFGetTypeID(CFTypeRef);
void CFRelease(CFTypeRef);
CFTypeRef CFRetain(CFTypeRef);
CFIndex CFGetRetainCount(CFTypeRef);
CFTypeID CFDataGetTypeID(void);
CFIndex CFDataGetLength(CFDataRef);
const uint8_t *CFDataGetBytePtr(CFDataRef);
void CFDataGetBytes(CFDataRef, CFIndex, uint8_t *);
CFTypeID CFStringGetTypeID(void);
CFIndex CFStringGetLength(CFStringRef);
CFIndex CFDictionaryGetCount(CFDictionaryRef);
typedef const struct __CFNumber *CFNumberRef;
typedef long CFNumberType;
enum { kCFNumberSInt32Type = 3 };
typedef struct { CFIndex version; } CFDictionaryKeyCallBacks, CFDictionaryValueCallBacks;
extern const CFDictionaryKeyCallBacks kCFTypeDictionaryKeyCallBacks;
extern const CFDictionaryValueCallBacks kCFTypeDictionaryValueCallBacks;
CFNumberRef CFNumberCreate(CFAllocatorRef, CFNumberType, const void *);
CFDictionaryRef CFDictionaryCreate(CFAllocatorRef, const void **, const void **, CFIndex,
    const CFDictionaryKeyCallBacks *, const CFDictionaryValueCallBacks *);
/* The real CFSTR() expands to a call to this exported function. */
const CFStringRef __CFStringMakeConstantString(const char *);
#define CFSTR(cStr) __CFStringMakeConstantString("" cStr "")
#endif
