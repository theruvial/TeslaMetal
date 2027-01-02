// SPDX-License-Identifier: MIT
// When the layer can't make something the desktop asks for, returning nil ends the session: WindowServer stops and
// every open app closes. Seen several times up to 2026-12-30, each time with another cause (gap review, item 1). The
// desktop now gets a stand-in instead: a pipeline that draws nothing, or a picture that nothing is written to. What it
// would have shown is missing, and the log says so. Every other program still gets nil, and can handle it.

// Libraries, functions, samplers and the heaps themselves are not covered: those still come back nil.

// TVK_STAND_IN=1 lets a test program have the same, as only WindowServer could otherwise.
static BOOL standsIn(void){
    const char *e=getenv("TVK_STAND_IN");
    return desktopProgram()||(e&&!strcmp(e,"1"));
}
// One pixel, made while there is still room for it. Sampling a stand-in picture reads it.
static TVTexture *blank;
static TVTexture *makeTexture(MTLTextureDescriptor *d,BOOL timed);
static void makeBlank(void){
    if(!standsIn())return;
    MTLTextureDescriptor *d=[MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
        width:1 height:1 mipmapped:NO];
    d.storageMode=MTLStorageModeShared;d.usage=MTLTextureUsageShaderRead;
    blank=makeTexture(d,NO);
    // Transparent black, whatever reads a stand-in.
    uint32_t nothing=0;
    [blank replaceRegion:MTLRegionMake2D(0,0,1,1) mipmapLevel:0 withBytes:&nothing bytesPerRow:4];
    if(!blank)NSLog(@"TVKMetal STAND-IN: no blank picture, so a picture that can't be made stays nil");
}
// A view that can't be made of a picture that exists.
static TVTexture *standInView(TVTexture *b,MTLPixelFormat pixel,MTLTextureType kind){
    if(!blank||!standsIn()||![b isKindOfClass:[TVTexture class]])return nil;
    TVTexture *t=lend(blank);
    t->standIn=YES;t->w=b->w;t->h=b->h;t->deep=b->deep;t->pixel=pixel;t->texel=texelBytes(pixel)?:b->texel;
    t->storage=b->storage;t->usage=b->usage;t->kind=kind;t->samples=b->samples;
    t->levels=b->levels;t->level=0;t->slice=0;t->slices=b->slices;
    NSLog(@"TVKMetal STAND-IN view: format %lu of a %ux%u picture could not be made",(unsigned long)pixel,b->w,b->h);
    return t;
}
static TVTexture *standInTexture(MTLTextureDescriptor *d,IOSurfaceRef surface){
    if(!blank||!standsIn())return nil;
    TVTexture *t=lend(blank);
    t->standIn=YES;t->backing=(__bridge id)surface;
    t->w=d.width;t->h=d.height;t->deep=d.depth;t->pixel=d.pixelFormat;t->texel=texelBytes(d.pixelFormat)?:1;
    t->storage=d.storageMode;t->usage=d.usage;t->kind=d.textureType;t->samples=d.sampleCount;
    t->levels=d.mipmapLevelCount;t->level=0;t->slice=0;
    t->slices=d.arrayLength*(d.textureType==MTLTextureTypeCube||d.textureType==MTLTextureTypeCubeArray?6:1);
    NSLog(@"TVKMetal STAND-IN picture: %lux%lu format %lu could not be made, its contents are missing",
        (unsigned long)d.width,(unsigned long)d.height,(unsigned long)d.pixelFormat);
    return t;
}
