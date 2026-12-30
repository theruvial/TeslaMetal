/* SPDX-License-Identifier: MIT
 * Bulk pixel cases for the Metal layer (piece 3): blend,
 * write mask, depth compare, sampler, vertex formats, cull/winding.
 * One JSON line per case, in the style of metal/tests/tests.m, but the
 * run continues past a failure so one run reports the whole set.
 * Expected pixels come from ref3.h, an independent CPU reference that
 * shares no code with the conversion tables or the driver.
 *
 * Build from the project root, after building libTVKMetal (same flags
 * as metal/tests/build.sh):
 *   xcrun clang -arch x86_64 -mmacosx-version-min=12.0 -std=c11 -O2 \
 *     -fobjc-arc -fblocks -Wall -Wextra -Wno-unused-function \
 *     -Lbuild -lTVKMetal -Wl,-rpath,@executable_path \
 *     -framework Metal -framework Foundation -framework QuartzCore \
 *     tests/cases/cases.m -o build/tvk-metal-cases
 * Run: ./build/tvk-metal-cases [fixtures-dir]
 *   fixtures-dir defaults to tests/cases/fixtures (the .air files
 *   assembled from the .ll sources beside them by llvm-as).
 */
#include "../../metal/tests/render.h"
#include "ref3.h"
#include "cases.inc"
extern id<MTLDevice> TVKMetalCreateDevice(void);

static NSString *fixdir = @"tests/cases/fixtures";
static id<MTLDevice> dev;
static id<MTLCommandQueue> queue;
static id<MTLFunction> flatv, colorf, texturef;

static id<MTLFunction> loadfn(NSString *stem, NSString *name)
{
    NSString *path = [NSString stringWithFormat:@"%@/%@.air", fixdir, stem];
    NSError *error = nil;
    id<MTLLibrary> lib = [dev newLibraryWithURL:[NSURL fileURLWithPath:path] error:&error];
    if (!lib) { fprintf(stderr, "AIR load failed %s: %s\n", stem.UTF8String,
                        error.localizedDescription.UTF8String); return nil; }
    return [lib newFunctionWithName:name];
}
static MTLVertexDescriptor *vdesc2(NSUInteger stride)
{
    MTLVertexDescriptor *v = [MTLVertexDescriptor vertexDescriptor];
    v.attributes[0].format = MTLVertexFormatFloat4; v.attributes[0].offset = 0; v.attributes[0].bufferIndex = 0;
    v.attributes[1].format = MTLVertexFormatFloat4; v.attributes[1].offset = 16; v.attributes[1].bufferIndex = 0;
    v.layouts[0].stride = stride; v.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
    return v;
}
static id<MTLRenderPipelineState> mkpipe(id<MTLFunction> vf, id<MTLFunction> ff,
                                         MTLVertexDescriptor *vd, BOOL depth,
                                         const struct tvk_case *blend, NSUInteger mask)
{
    MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new];
    p.vertexFunction = vf; p.fragmentFunction = ff;
    if (vd) p.vertexDescriptor = vd;
    p.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
    if (depth) p.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
    if (blend) {
        MTLRenderPipelineColorAttachmentDescriptor *a = p.colorAttachments[0];
        a.blendingEnabled = blend->i[6] ? YES : NO;
        a.sourceRGBBlendFactor = (MTLBlendFactor)blend->i[0];
        a.destinationRGBBlendFactor = (MTLBlendFactor)blend->i[1];
        a.sourceAlphaBlendFactor = (MTLBlendFactor)blend->i[2];
        a.destinationAlphaBlendFactor = (MTLBlendFactor)blend->i[3];
        a.rgbBlendOperation = (MTLBlendOperation)blend->i[4];
        a.alphaBlendOperation = (MTLBlendOperation)blend->i[5];
        a.writeMask = (MTLColorWriteMask)mask;
    } else if (mask != MTLColorWriteMaskAll) {
        p.colorAttachments[0].writeMask = (MTLColorWriteMask)mask;
    }
    NSError *error = nil;
    id<MTLRenderPipelineState> s = [dev newRenderPipelineStateWithDescriptor:p error:&error];
    if (!s && error) fprintf(stderr, "pipeline: %s\n", error.localizedDescription.UTF8String);
    return s;
}
static MTLRenderPassDescriptor *mkpass(id<MTLTexture> color, id<MTLTexture> depth,
                                       const double clear[4])
{
    MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor];
    p.colorAttachments[0].texture = color;
    p.colorAttachments[0].loadAction = MTLLoadActionClear;
    p.colorAttachments[0].clearColor = MTLClearColorMake(clear[0], clear[1], clear[2], clear[3]);
    p.colorAttachments[0].storeAction = MTLStoreActionStore;
    if (depth) {
        p.depthAttachment.texture = depth;
        p.depthAttachment.loadAction = MTLLoadActionClear;
        p.depthAttachment.clearDepth = 1;
        p.depthAttachment.storeAction = MTLStoreActionDontCare;
    }
    return p;
}
static id<MTLTexture> target(void)
{
    return image2d(dev, MTLPixelFormatRGBA8Unorm, TVK_W, TVK_H, MTLTextureUsageRenderTarget);
}
static int check(id<MTLTexture> color, const struct tvk_case *c)
{
    uint8_t actual[TVK_W * TVK_H * 4] = { 0 };
    [color getBytes:actual bytesPerRow:TVK_W * 4
        fromRegion:MTLRegionMake2D(0, 0, TVK_W, TVK_H) mipmapLevel:0];
    return ref3_verify(c, actual);
}
static id<MTLBuffer> points(const float pos[3][4], const double col[4])
{
    struct point t[3];
    for (int i = 0; i < 3; i++) {
        memcpy(t[i].p, pos[i], sizeof t[i].p);
        for (int j = 0; j < 4; j++) t[i].color[j] = (float)col[j];
    }
    return shared(dev, t, sizeof t);
}
static const float FULL[3][4] = { { -1, -1, 0.5, 1 }, { 3, -1, 0.5, 1 }, { -1, 3, 0.5, 1 } };
static int draw_simple(const struct tvk_case *c, id<MTLRenderPipelineState> ps,
                       id<MTLBuffer> vb, const double clear[4])
{
    id<MTLTexture> color = target();
    if (!color || !ps) return 0;
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    id<MTLRenderCommandEncoder> e = [cmd renderCommandEncoderWithDescriptor:mkpass(color, nil, clear)];
    if (!e) return 0;
    [e setRenderPipelineState:ps];
    [e setVertexBuffer:vb offset:0 atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
    return submit(cmd) && check(color, c);
}

static int run_blend(const struct tvk_case *c)
{
    id<MTLRenderPipelineState> ps = mkpipe(flatv, colorf, vdesc2(32), NO, c, MTLColorWriteMaskAll);
    if (c->refuse) return ps == nil;
    if (!ps) return 0;
    id<MTLTexture> color = target();
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    id<MTLRenderCommandEncoder> e = [cmd renderCommandEncoderWithDescriptor:mkpass(color, nil, c->f + 4)];
    if (!e) return 0;
    [e setRenderPipelineState:ps];
    [e setBlendColorRed:(float)c->f[8] green:(float)c->f[9] blue:(float)c->f[10] alpha:(float)c->f[11]];
    [e setVertexBuffer:points(FULL, c->f) offset:0 atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
    return submit(cmd) && check(color, c);
}
static int run_mask(const struct tvk_case *c)
{
    id<MTLRenderPipelineState> ps = mkpipe(flatv, colorf, vdesc2(32), NO, NULL, (NSUInteger)c->i[0]);
    if (!ps) return 0;
    return draw_simple(c, ps, points(FULL, c->f), c->f + 4);
}
static id<MTLDepthStencilState> mkdepth(int fn, int write)
{
    MTLDepthStencilDescriptor *s = [MTLDepthStencilDescriptor new];
    s.depthCompareFunction = (MTLCompareFunction)fn;
    s.depthWriteEnabled = write ? YES : NO;
    return [dev newDepthStencilStateWithDescriptor:s];
}
static int run_compare(const struct tvk_case *c)
{
    id<MTLRenderPipelineState> ps = mkpipe(flatv, colorf, vdesc2(32), YES, NULL, MTLColorWriteMaskAll);
    id<MTLTexture> color = target();
    id<MTLTexture> depth = image2d(dev, MTLPixelFormatDepth32Float, TVK_W, TVK_H, MTLTextureUsageRenderTarget);
    if (!ps || !color || !depth) return 0;
    const double black[4] = { 0, 0, 0, 1 };
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    id<MTLRenderCommandEncoder> e = [cmd renderCommandEncoderWithDescriptor:mkpass(color, depth, black)];
    if (!e) return 0;
    [e setRenderPipelineState:ps];
    float zpos[3][4];
    for (int d = 0; d < 3; d++) {
        memcpy(zpos, FULL, sizeof zpos);
        for (int v = 0; v < 3; v++) zpos[v][2] = (float)c->f[d];
        if (d == 0) [e setDepthStencilState:mkdepth(7, 1)];
        else if (d == 1) {
            if (c->i[4]) [e setDepthStencilState:nil];
            else [e setDepthStencilState:mkdepth(c->i[0], c->i[1])];
        } else {
            if (!c->i[2]) break;
            [e setDepthStencilState:mkdepth(c->i[3], 1)];
        }
        [e setVertexBuffer:points(zpos, c->f + 4 + 4 * d) offset:0 atIndex:0];
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    }
    [e endEncoding];
    return submit(cmd) && check(color, c);
}
static int run_sampler(const struct tvk_case *c)
{
    id<MTLTexture> tex;
    if (c->i[9]) {
        /* mipmapped texture: the data blob is the levels 4x4, 2x2, 1x1
         * concatenated (64 + 16 + 4 bytes); upload each level. */
        MTLTextureDescriptor *d = [MTLTextureDescriptor
            texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:4 height:4 mipmapped:YES];
        d.usage = MTLTextureUsageShaderRead;
        tex = [dev newTextureWithDescriptor:d];
        if (!tex) return 0;
        [tex replaceRegion:MTLRegionMake2D(0, 0, 4, 4) mipmapLevel:0 withBytes:c->data bytesPerRow:16];
        [tex replaceRegion:MTLRegionMake2D(0, 0, 2, 2) mipmapLevel:1 withBytes:c->data + 64 bytesPerRow:8];
        [tex replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:2 withBytes:c->data + 80 bytesPerRow:4];
    } else {
        tex = image2d(dev, MTLPixelFormatRGBA8Unorm, 4, 4, MTLTextureUsageShaderRead);
        if (!tex) return 0;
        [tex replaceRegion:MTLRegionMake2D(0, 0, 4, 4) mipmapLevel:0 withBytes:c->data bytesPerRow:16];
    }
    MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
    sd.sAddressMode = (MTLSamplerAddressMode)c->i[0];
    sd.tAddressMode = (MTLSamplerAddressMode)c->i[1];
    sd.minFilter = (MTLSamplerMinMagFilter)c->i[2];
    sd.magFilter = (MTLSamplerMinMagFilter)c->i[3];
    sd.mipFilter = (MTLSamplerMipFilter)c->i[4];
    sd.borderColor = (MTLSamplerBorderColor)c->i[5];
    sd.maxAnisotropy = (NSUInteger)c->i[6];
    sd.normalizedCoordinates = c->i[7] ? YES : NO;
    sd.compareFunction = (MTLCompareFunction)c->i[8];
    id<MTLSamplerState> samp = [dev newSamplerStateWithDescriptor:sd];
    if (c->refuse == REF_SAMPLER) return samp == nil;
    if (!samp) return 0;
    id<MTLRenderPipelineState> ps = mkpipe(flatv, texturef, vdesc2(32), NO, NULL, MTLColorWriteMaskAll);
    if (!ps) return 0;
    /* uv affine is in pixel-centre coordinates: u = f0 + f2*(px+.5).
     * Fullscreen-triangle vertices sit at pixel coords (0,48), (128,48),
     * (0,-48); evaluate the same affine there. (Pixel coords are FULL's
     * clip coords under the viewport mapping px=(x+1)/2*TVK_W,
     * py=(1-y)/2*TVK_H at 64x48; check_sampler_geometry.py re-derives
     * them from FULL so these constants cannot drift from it again.) */
    struct point t[3];
    const double vx[3] = { 0, 128, 0 }, vy[3] = { 48, 48, -48 };
    for (int i = 0; i < 3; i++) {
        memcpy(t[i].p, FULL[i], sizeof t[i].p);
        t[i].color[0] = (float)(c->f[0] + c->f[2] * vx[i]);
        t[i].color[1] = (float)(c->f[1] + c->f[3] * vy[i]);
        t[i].color[2] = 0; t[i].color[3] = 1;
    }
    id<MTLTexture> color = target();
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    const double black[4] = { 0, 0, 0, 1 };
    id<MTLRenderCommandEncoder> e = [cmd renderCommandEncoderWithDescriptor:mkpass(color, nil, black)];
    if (!e) return 0;
    [e setRenderPipelineState:ps];
    [e setVertexBuffer:shared(dev, t, sizeof t) offset:0 atIndex:0];
    [e setFragmentTexture:tex atIndex:0];
    [e setFragmentSamplerState:samp atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
    return submit(cmd) && check(color, c);
}
static const char *shape_stem(int format, char *buf)
{
    const struct vfmt_info *in = vfmt_info(format);
    const char *base = "f";
    if (in) switch (in->kind) {
    case K_U8: base = "u8"; break;
    case K_S8: base = "s8"; break;
    case K_U16: base = "u16"; break;
    case K_S16: base = "s16"; break;
    case K_U32: base = "u32"; break;
    case K_S32: base = "s32"; break;
    case K_HALF: base = "h"; break;
    case K_PKU: base = "pku"; break;
    default: base = "f"; break;
    }
    sprintf(buf, "vfmt_%s_%d", base, in ? in->count : 4);
    return buf;
}
static int run_vfmt(const struct tvk_case *c)
{
    char stem[32];
    id<MTLFunction> vf = loadfn([NSString stringWithUTF8String:shape_stem(c->i[0], stem)], @"vfmt_v");
    if (!vf) return 0;
    MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor];
    vd.attributes[0].format = MTLVertexFormatFloat4; vd.attributes[0].offset = 0; vd.attributes[0].bufferIndex = 0;
    vd.attributes[1].format = (MTLVertexFormat)c->i[0]; vd.attributes[1].offset = 16; vd.attributes[1].bufferIndex = 0;
    vd.layouts[0].stride = c->data_len / 3; vd.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
    id<MTLRenderPipelineState> ps = mkpipe(vf, colorf, vd, NO, NULL, MTLColorWriteMaskAll);
    if (!ps) return 0;
    return draw_simple(c, ps, shared(dev, c->data, c->data_len), c->f);
}
static int run_cull(const struct tvk_case *c)
{
    static const float CCW[3][4] = { { -0.75, -0.75, 0.5, 1 }, { 0.75, -0.75, 0.5, 1 }, { -0.75, 0.75, 0.5, 1 } };
    static const float CW[3][4] = { { -0.75, -0.75, 0.5, 1 }, { -0.75, 0.75, 0.5, 1 }, { 0.75, -0.75, 0.5, 1 } };
    id<MTLRenderPipelineState> ps = mkpipe(flatv, colorf, vdesc2(32), NO, NULL, MTLColorWriteMaskAll);
    if (!ps) return 0;
    id<MTLTexture> color = target();
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    id<MTLRenderCommandEncoder> e = [cmd renderCommandEncoderWithDescriptor:mkpass(color, nil, c->f + 4)];
    if (!e) return 0;
    [e setRenderPipelineState:ps];
    [e setCullMode:(MTLCullMode)c->i[0]];
    [e setFrontFacingWinding:(MTLWinding)c->i[1]];
    [e setVertexBuffer:points(c->i[2] ? CW : CCW, c->f) offset:0 atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
    return submit(cmd) && check(color, c);
}

/* ------------------------------------------------------------ desktop */
/* Round 6, piece 2: desktop-shaped cases. The draw list is the case's
 * data blob (see ref3.h); each draw is an axis-aligned rectangle in
 * target pixels drawn as two triangles whose six vertices all carry
 * the draw's colour, so coverage is the rectangle exactly. */
static MTLRenderPassDescriptor *mkpass2(id<MTLTexture> color, MTLLoadAction load,
                                        const double clear[4])
{
    MTLRenderPassDescriptor *p = [MTLRenderPassDescriptor renderPassDescriptor];
    p.colorAttachments[0].texture = color;
    p.colorAttachments[0].loadAction = load;
    p.colorAttachments[0].clearColor = MTLClearColorMake(clear[0], clear[1], clear[2], clear[3]);
    p.colorAttachments[0].storeAction = MTLStoreActionStore;
    return p;
}
static struct point desk_vb[6 * 1024];
static id<MTLBuffer> desk_verts(const struct tvk_case *c)
{
    unsigned total = c->data_len / 8;
    if (total > 1024) return nil;
    for (unsigned k = 0; k < total; k++) {
        const uint8_t *d = c->data + 8 * k;
        double X0 = d[0] * 2.0 / TVK_W - 1, X1 = d[2] * 2.0 / TVK_W - 1;
        double Y0 = 1 - d[1] * 2.0 / TVK_H, Y1 = 1 - d[3] * 2.0 / TVK_H;
        /* corners BL, BR, TL / BR, TR, TL (pixel y down -> NDC y up) */
        const double cx[6] = { X0, X1, X0, X1, X1, X0 };
        const double cy[6] = { Y1, Y1, Y0, Y1, Y0, Y0 };
        for (int v = 0; v < 6; v++) {
            struct point *q = &desk_vb[6 * k + v];
            q->p[0] = (float)cx[v]; q->p[1] = (float)cy[v]; q->p[2] = 0.5f; q->p[3] = 1;
            for (int j = 0; j < 4; j++) q->color[j] = d[4 + j] / 255.0f;
        }
    }
    return shared(dev, desk_vb, sizeof(struct point) * 6 * total);
}
static void desk_draws(id<MTLRenderCommandEncoder> e, unsigned first, unsigned n)
{
    for (unsigned k = 0; k < n; k++)
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:6 * (first + k) vertexCount:6];
}
/* All of the case's draws over `passes` render passes in ONE command
 * buffer on one surface: clear first, load+store after. Draws are
 * split base/rem like the generator (pass p gets base + (p < rem)).
 * When att1 is set the passes alternate att0/att1 (the wrap case). */
static int desk_passes(const struct tvk_case *c, id<MTLTexture> att0,
                       id<MTLTexture> att1, unsigned passes)
{
    id<MTLRenderPipelineState> ps = mkpipe(flatv, colorf, vdesc2(32), NO, NULL, MTLColorWriteMaskAll);
    if (!ps) return 0;
    id<MTLBuffer> vb = desk_verts(c);
    if (!vb) return 0;
    unsigned total = c->data_len / 8;
    unsigned base = total / passes, rem = total % passes, first = 0;
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    for (unsigned p = 0; p < passes; p++) {
        unsigned n = base + (p < rem ? 1 : 0);
        id<MTLTexture> att = (att1 && p % 2) ? att1 : att0;
        id<MTLRenderCommandEncoder> e = [cmd renderCommandEncoderWithDescriptor:
            mkpass2(att, p == 0 ? MTLLoadActionClear : MTLLoadActionLoad, c->f)];
        if (!e) return 0;
        [e setRenderPipelineState:ps];
        [e setVertexBuffer:vb offset:0 atIndex:0];
        desk_draws(e, first, n);
        [e endEncoding];
        first += n;
    }
    return submit(cmd);
}
static int run_desktop_churn(const struct tvk_case *c)
{
    id<MTLRenderPipelineState> ps = mkpipe(flatv, texturef, vdesc2(32), NO, NULL, MTLColorWriteMaskAll);
    MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
    sd.minFilter = MTLSamplerMinMagFilterNearest;
    sd.magFilter = MTLSamplerMinMagFilterNearest;
    id<MTLSamplerState> samp = [dev newSamplerStateWithDescriptor:sd];
    id<MTLTexture> color = target();
    if (!ps || !samp || !color) return 0;
    unsigned total = (unsigned)c->i[1], per = (unsigned)c->i[2];
    id<MTLCommandBuffer> last = nil;
    for (unsigned first = 0; first < total; first += per) {
        unsigned n = total - first < per ? total - first : per;
        /* Textures are made per command buffer, sampled once each,
         * and released as soon as the buffer is committed - the
         * desktop/ARC lifetime; the layer must keep what is in
         * flight alive until the work is done. */
        NSMutableArray *texs = [NSMutableArray array];
        for (unsigned k = 0; k < n; k++) {
            unsigned idx = first + k;
            id<MTLTexture> tx = image2d(dev, MTLPixelFormatRGBA8Unorm, 8, 8, MTLTextureUsageShaderRead);
            if (!tx) return 0;
            uint8_t fill[8 * 8 * 4];
            for (int px = 0; px < 64; px++) memcpy(fill + 4 * px, c->data + 4 * idx, 4);
            [tx replaceRegion:MTLRegionMake2D(0, 0, 8, 8) mipmapLevel:0 withBytes:fill bytesPerRow:32];
            [texs addObject:tx];
            /* cell idx of the 8x4 grid (8x12 px cells); uv 0..1 across it */
            double gx0 = (idx % 8) * 8, gy0 = (idx / 8) * 12;
            double X0 = gx0 * 2.0 / TVK_W - 1, X1 = (gx0 + 8) * 2.0 / TVK_W - 1;
            double Y0 = 1 - gy0 * 2.0 / TVK_H, Y1 = 1 - (gy0 + 12) * 2.0 / TVK_H;
            const double cx[6] = { X0, X1, X0, X1, X1, X0 };
            const double cy[6] = { Y1, Y1, Y0, Y1, Y0, Y0 };
            const double cu[6] = { 0, 1, 0, 1, 1, 0 };
            const double cv[6] = { 1, 1, 0, 1, 0, 0 };
            for (int v = 0; v < 6; v++) {
                struct point *q = &desk_vb[6 * k + v];
                q->p[0] = (float)cx[v]; q->p[1] = (float)cy[v]; q->p[2] = 0.5f; q->p[3] = 1;
                q->color[0] = (float)cu[v]; q->color[1] = (float)cv[v]; q->color[2] = 0; q->color[3] = 1;
            }
        }
        id<MTLCommandBuffer> cmd = [queue commandBuffer];
        id<MTLRenderCommandEncoder> e = [cmd renderCommandEncoderWithDescriptor:
            mkpass2(color, first == 0 ? MTLLoadActionClear : MTLLoadActionLoad, c->f)];
        if (!e) return 0;
        [e setRenderPipelineState:ps];
        [e setVertexBuffer:shared(dev, desk_vb, sizeof(struct point) * 6 * n) offset:0 atIndex:0];
        [e setFragmentSamplerState:samp atIndex:0];
        for (unsigned k = 0; k < n; k++) {
            [e setFragmentTexture:[texs objectAtIndex:k] atIndex:0];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:6 * k vertexCount:6];
        }
        [e endEncoding];
        [cmd commit];
        [texs removeAllObjects];   /* freed while the buffer may still run */
        last = cmd;
    }
    if (!last) return 0;
    [last waitUntilCompleted];
    if (last.error || last.status != MTLCommandBufferStatusCompleted) return 0;
    return check(color, c);
}
static int run_desktop_screenshot(const struct tvk_case *c)
{
    id<MTLRenderPipelineState> ps = mkpipe(flatv, colorf, vdesc2(32), NO, NULL, MTLColorWriteMaskAll);
    id<MTLTexture> color = target();
    if (!ps || !color) return 0;
    id<MTLBuffer> vb = desk_verts(c);
    if (!vb) return 0;
    unsigned mid = (unsigned)c->i[1], total = c->data_len / 8;
    id<MTLCommandBuffer> cmd1 = [queue commandBuffer];
    id<MTLRenderCommandEncoder> e1 = [cmd1 renderCommandEncoderWithDescriptor:
        mkpass2(color, MTLLoadActionClear, c->f)];
    if (!e1) return 0;
    [e1 setRenderPipelineState:ps];
    [e1 setVertexBuffer:vb offset:0 atIndex:0];
    desk_draws(e1, 0, mid);
    [e1 endEncoding];
    [cmd1 commit];
    /* The next frame is fully encoded before the screenshot is
     * taken, and stays uncommitted while it is read back: the
     * readback must show exactly the first stage's draws. */
    id<MTLCommandBuffer> cmd2 = [queue commandBuffer];
    id<MTLRenderCommandEncoder> e2 = [cmd2 renderCommandEncoderWithDescriptor:
        mkpass2(color, MTLLoadActionLoad, c->f)];
    if (!e2) return 0;
    [e2 setRenderPipelineState:ps];
    [e2 setVertexBuffer:vb offset:0 atIndex:0];
    desk_draws(e2, mid, total - mid);
    [e2 endEncoding];
    [cmd1 waitUntilCompleted];
    if (cmd1.error || cmd1.status != MTLCommandBufferStatusCompleted) return 0;
    uint8_t shot[TVK_W * TVK_H * 4] = { 0 };
    [color getBytes:shot bytesPerRow:TVK_W * 4
        fromRegion:MTLRegionMake2D(0, 0, TVK_W, TVK_H) mipmapLevel:0];
    if (!ref3_verify_upto(c, shot, mid)) return 0;
    return submit(cmd2) && check(color, c);
}
static int run_desktop(const struct tvk_case *c)
{
    switch (c->i[0]) {
    case 0: {
        id<MTLTexture> color = target();
        if (!color) return 0;
        return desk_passes(c, color, nil, (unsigned)c->i[1]) && check(color, c);
    }
    case 1: return run_desktop_churn(c);
    case 2: {
        id<MTLTexture> base = image2d(dev, MTLPixelFormatRGBA8Unorm, TVK_W, TVK_H,
                                      MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
        if (!base) return 0;
        id<MTLTexture> viewA = [base newTextureViewWithPixelFormat:MTLPixelFormatRGBA8Unorm];
        id<MTLTexture> viewB = [base newTextureViewWithPixelFormat:MTLPixelFormatRGBA8Unorm];
        if (!viewA || !viewB) return 0;
        return desk_passes(c, viewA, base, (unsigned)c->i[2]) && check(viewB, c);
    }
    case 3: return run_desktop_screenshot(c);
    }
    return 0;
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        if (argc > 1) fixdir = [NSString stringWithUTF8String:argv[1]];
        dev = TVKMetalCreateDevice();
        queue = [dev newCommandQueue];
        if (!dev || !queue) { printf("{\"test\":\"device\",\"pass\":false}\n"); return 1; }
        flatv = loadfn(@"flat", @"flat_v");
        colorf = loadfn(@"color", @"color_f");
        texturef = loadfn(@"texture", @"texture_f");
        if (!flatv || !colorf || !texturef) return 1;
        int failed = 0;
        for (unsigned k = 0; k < tvk_case_count; k++) {
            const struct tvk_case *c = &tvk_cases[k];
            int ok = 0;
            @autoreleasepool {
                switch (c->family) {
                case FAM_BLEND:   ok = run_blend(c); break;
                case FAM_MASK:    ok = run_mask(c); break;
                case FAM_COMPARE: ok = run_compare(c); break;
                case FAM_SAMPLER: ok = run_sampler(c); break;
                case FAM_VFMT:    ok = run_vfmt(c); break;
                case FAM_CULL:    ok = run_cull(c); break;
                case FAM_DESKTOP: ok = run_desktop(c); break;
                }
            }
            printf("{\"test\":\"%s\",\"pass\":%s}\n", c->name, ok ? "true" : "false");
            fflush(stdout);
            if (!ok) failed++;
        }
        fprintf(stderr, "%u cases, %d failed\n", tvk_case_count, failed);
        return failed ? 1 : 0;
    }
}
