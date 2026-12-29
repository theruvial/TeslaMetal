// Parts copyright (c) 2026 NullMoth Systems. Changed for TeslaMetal, December 2026.
// SPDX-License-Identifier: GPL-3.0-only
// WindowServer builds its shaders with function constants (first try, 2026-12-28).
// Reading an MTLFunctionConstantValues back follows NullMoth Systems'
// NVMTLObjects.m (2026), GPL-3.0-only, so it stays in this GPL plug-in. The
// Metal layer receives plain rows.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <objc/message.h>
#import <objc/runtime.h>
#import <os/log.h>

typedef id (*NewList)(id, SEL) NS_RETURNS_RETAINED;
// Not NS_RETURNS_RETAINED: "tvkFunctionWithName" is outside ARC's "new" family, so
// the layer returns it unretained. Claiming it here released every function once
// too often, and WindowServer died in setFragmentFunction: (2026-12-28, 23:12).
typedef id (*LayerFunction)(id, SEL, id, id);

static size_t width(NSUInteger type) {
    static const struct { NSUInteger base; size_t bytes; } families[] = {
        {MTLDataTypeFloat, 4}, {MTLDataTypeHalf, 2}, {MTLDataTypeInt, 4}, {MTLDataTypeUInt, 4},
        {MTLDataTypeShort, 2}, {MTLDataTypeUShort, 2}, {MTLDataTypeChar, 1}, {MTLDataTypeUChar, 1},
        {MTLDataTypeBool, 1}};
    for (size_t i = 0; i < sizeof families / sizeof *families; ++i)
        if (type >= families[i].base && type <= families[i].base + 3)
            return families[i].bytes * (type - families[i].base + 1);
    return 0;
}

static BOOL collect(id values, const char *list, const char *key, NSMutableArray *rows) {
    SEL sel = sel_registerName(list);
    if (![values respondsToSelector:sel]) return NO;
    NSArray *found = ((NewList)objc_msgSend)(values, sel);
    for (id v in found) {
        Ivar k = class_getInstanceVariable([v class], key);
        Ivar t = class_getInstanceVariable([v class], "_dataType");
        Ivar d = class_getInstanceVariable([v class], "_data");
        if (!k || !t || !d) return NO;
        const uint8_t *base = (const uint8_t *)(__bridge void *)v;
        NSUInteger type = *(const NSUInteger *)(base + ivar_getOffset(t));
        const void *data = *(const void *const *)(base + ivar_getOffset(d));
        size_t n = width(type);
        if (!n || !data) return NO;
        BOOL named = !strcmp(key, "_name");
        id name = named ? object_getIvar(v, k) : @(*(const NSUInteger *)(base + ivar_getOffset(k)));
        if (!name) return NO;
        [rows addObject:@{named ? @"name" : @"index": name, @"type": @(type),
                          @"data": [NSData dataWithBytes:data length:n]}];
    }
    return YES;
}

static id make(id self, SEL cmd, NSString *name, MTLFunctionConstantValues *values, NSError **error)
    __attribute__((ns_returns_retained));
static id make(id self, SEL cmd, NSString *name, MTLFunctionConstantValues *values, NSError **error) {
    (void)cmd;
    if (error) *error = nil;
    NSMutableArray *rows = [NSMutableArray array];
    BOOL ok = !values || (collect(values, "newIndexedConstantArray", "_index", rows) &&
                          collect(values, "newNamedConstantArray", "_name", rows));
    id f = ok ? ((LayerFunction)objc_msgSend)(
                    self, sel_registerName("tvkFunctionWithName:constants:"), name, rows) : nil;
    os_log(OS_LOG_DEFAULT, "TVKAccelMetal function %{public}@ constants=%lu read=%d made=%d",
           name, (unsigned long)rows.count, ok, f != nil);
    if (!f && error) *error = [NSError errorWithDomain:@"TVKAccelMetal" code:1 userInfo:nil];
    return f;
}

void tvkInstallConstants(Class layerLibrary) {
    if (layerLibrary)
        class_replaceMethod(layerLibrary, @selector(newFunctionWithName:constantValues:error:),
                            (IMP)make, "@@:@@^@");
}
