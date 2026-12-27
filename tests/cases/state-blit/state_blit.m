/* SPDX-License-Identifier: MIT
 * State + blit pixel cases for the Metal layer (piece 3b):
 * scissor, viewport, indexed draws, base vertex, instancing, setBytes
 * and blit copies. One JSON line per case, in the style of
 * tests/cases/cases.m, and the run continues past a failure so one
 * run reports the whole set.
 *
 * The case list comes from manifest-state-blit.jsonl at run time (name,
 * category, expected reference, driver_should_refuse) -- the manifest
 * is the single source, nothing here hardcodes which cases exist.
 * Expected pixels/bytes come from reference_state_blit.h, an
 * independent CPU reference that shares no code with the conversion
 * tables or the driver. The two refusal cases pass only on a CLEAN
 * refusal (an error or exception signal AND no draw/copy effect); an
 * unexpected success there is a failure, and the JSON line says which
 * happened ("expect":"refusal","refused":true/false,"signal":...).
 *
 * Build from the project root, after building libTVKMetal (same flags
 * as metal/tests/build.sh):
 *   xcrun clang -arch x86_64 -mmacosx-version-min=12.0 -std=c11 -O2 \
 *     -fobjc-arc -fblocks -Wall -Wextra -Wno-unused-function \
 *     -Lbuild -lTVKMetal -Wl,-rpath,@executable_path \
 *     -framework Metal -framework Foundation -framework QuartzCore \
 *     tests/cases/state-blit/state_blit.m -o build/tvk-metal-state-blit
 * Run: ./build/tvk-metal-state-blit [cases-dir]
 *   cases-dir defaults to tests/cases/state-blit (the manifest and
 *   the .air files assembled from the .ll sources beside them).
 */
#include "../../../metal/tests/render.h"
#include "reference_state_blit.h"
extern id<MTLDevice> TVKMetalCreateDevice(void);

static NSString *dir = @"tests/cases/state-blit";
static id<MTLDevice> dev;
static id<MTLCommandQueue> queue;

/* ---------- manifest ---------- */
struct sb_case {
    char name[64];
    char category[32];
    char fixture[32];   /* "" when the manifest says null */
    char expected[64];  /* reference symbol, or "refusal: ..." text */
    int refuse;
};
static struct sb_case cases[64];
static int case_count;

static int load_manifest(void)
{
    NSString *path = [NSString stringWithFormat:@"%@/manifest-state-blit.jsonl", dir];
    NSString *text = [NSString stringWithContentsOfFile:path
        encoding:NSUTF8StringEncoding error:nil];
    if (!text) { fprintf(stderr, "manifest not found: %s\n", path.UTF8String); return 0; }
    for (NSString *line in [text componentsSeparatedByCharactersInSet:
                            [NSCharacterSet newlineCharacterSet]]) {
        if (line.length == 0) continue;
        NSData *data = [line dataUsingEncoding:NSUTF8StringEncoding];
        NSDictionary *j = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
        if (!j) { fprintf(stderr, "manifest line not JSON: %s\n", line.UTF8String); return 0; }
        if (case_count >= 64) { fprintf(stderr, "too many cases\n"); return 0; }
        struct sb_case *c = &cases[case_count++];
        memset(c, 0, sizeof *c);
        snprintf(c->name, sizeof c->name, "%s", [j[@"name"] UTF8String]);
        snprintf(c->category, sizeof c->category, "%s", [j[@"category"] UTF8String]);
        if (j[@"fixture"] != [NSNull null])
            snprintf(c->fixture, sizeof c->fixture, "%s", [j[@"fixture"] UTF8String]);
        snprintf(c->expected, sizeof c->expected, "%s", [j[@"expected"] UTF8String]);
        c->refuse = [j[@"driver_should_refuse"] boolValue];
    }
    return case_count > 0;
}

/* ---------- expected references, keyed by the manifest's names ---------- */
typedef void (*pix_fn)(int, int, uint8_t[4]);
typedef void (*buf_fn)(uint8_t *);
static const struct { const char *name; pix_fn fn; } pix_refs[] = {
    { "sb_exp_scissor_inside", sb_exp_scissor_inside },
    { "sb_exp_scissor_partial", sb_exp_scissor_partial },
    { "sb_exp_scissor_excluding", sb_exp_scissor_excluding },
    { "sb_exp_viewport_full", sb_exp_viewport_full },
    { "sb_exp_viewport_subrect", sb_exp_viewport_subrect },
    { "sb_exp_viewport_offset", sb_exp_viewport_offset },
    { "sb_exp_index_quads", sb_exp_index_quads },
    { "sb_exp_base_vertex", sb_exp_base_vertex },
    { "sb_exp_instancing_count1", sb_exp_instancing_count1 },
    { "sb_exp_instancing_count4", sb_exp_instancing_count4 },
    { "sb_exp_setbytes_4", sb_exp_setbytes_4 },
    { "sb_exp_setbytes_16", sb_exp_setbytes_16 },
    { "sb_exp_setbytes_4096", sb_exp_setbytes_4096 },
};
static const struct { const char *name; buf_fn fn; } buf_refs[] = {
    { "sb_ref_blit_buffer_full", (buf_fn)sb_ref_blit_buffer_full },
    { "sb_ref_blit_buffer_src_offset", (buf_fn)sb_ref_blit_buffer_src_offset },
    { "sb_ref_blit_buffer_dst_offset", (buf_fn)sb_ref_blit_buffer_dst_offset },
    { "sb_ref_blit_texture_subrect", (buf_fn)sb_ref_blit_texture_subrect },
    { "sb_ref_blit_buffer_to_texture", (buf_fn)sb_ref_blit_buffer_to_texture },
};
static pix_fn find_pix(const char *name)
{
    for (unsigned i = 0; i < sizeof pix_refs / sizeof pix_refs[0]; i++)
        if (!strcmp(pix_refs[i].name, name)) return pix_refs[i].fn;
    return NULL;
}
static buf_fn find_buf(const char *name)
{
    for (unsigned i = 0; i < sizeof buf_refs / sizeof buf_refs[0]; i++)
        if (!strcmp(buf_refs[i].name, name)) return buf_refs[i].fn;
    return NULL;
}

/* ---------- shared helpers (style of cases.m) ---------- */
static id<MTLFunction> loadfn(NSString *stem, NSString *name)
{
    NSString *path = [NSString stringWithFormat:@"%@/%@.air", dir, stem];
    NSError *error = nil;
    id<MTLLibrary> lib = [dev newLibraryWithURL:[NSURL fileURLWithPath:path] error:&error];
    if (!lib) { fprintf(stderr, "AIR load failed %s: %s\n", stem.UTF8String,
                        error.localizedDescription.UTF8String); return nil; }
    return [lib newFunctionWithName:name];
}
/* The vertex function a manifest fixture names: "flat+color" -> flat_v
 * from flat.air; the fragment is always color_f from color.air. */
static int load_fixture(const struct sb_case *c, id<MTLFunction> *vf, id<MTLFunction> *ff)
{
    char stem[32];
    snprintf(stem, sizeof stem, "%s", c->fixture);
    char *plus = strchr(stem, '+');
    if (plus) *plus = 0;
    *vf = loadfn([NSString stringWithUTF8String:stem],
                 [NSString stringWithFormat:@"%s_v", stem]);
    *ff = loadfn(@"color", @"color_f");
    return *vf && *ff;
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
                                         MTLVertexDescriptor *vd)
{
    MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new];
    p.vertexFunction = vf; p.fragmentFunction = ff;
    if (vd) p.vertexDescriptor = vd;
    p.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA8Unorm;
    NSError *error = nil;
    id<MTLRenderPipelineState> s = [dev newRenderPipelineStateWithDescriptor:p error:&error];
    if (!s && error) fprintf(stderr, "pipeline: %s\n", error.localizedDescription.UTF8String);
    return s;
}
static id<MTLTexture> target(void)
{
    return image2d(dev, MTLPixelFormatRGBA8Unorm, SB_W, SB_H, MTLTextureUsageRenderTarget);
}
/* tol is per-channel; 0 everywhere except setbytes-16 (see manifest). */
static int verify(id<MTLTexture> color, pix_fn exp, int tol)
{
    if (!exp) { fprintf(stderr, "no reference for this case\n"); return 0; }
    uint8_t actual[SB_W * SB_H * 4] = { 0 };
    [color getBytes:actual bytesPerRow:SB_W * 4
        fromRegion:MTLRegionMake2D(0, 0, SB_W, SB_H) mipmapLevel:0];
    for (int y = 0; y < SB_H; y++) for (int x = 0; x < SB_W; x++) {
        uint8_t want[4];
        exp(x, y, want);
        const uint8_t *got = actual + 4 * (y * SB_W + x);
        for (int ch = 0; ch < 4; ch++)
            if (abs((int)got[ch] - (int)want[ch]) > tol) return 0;
    }
    return 1;
}
static int verify_bytes(id<MTLTexture> color, const uint8_t *want)
{
    uint8_t actual[SB_W * SB_H * 4] = { 0 };
    [color getBytes:actual bytesPerRow:SB_W * 4
        fromRegion:MTLRegionMake2D(0, 0, SB_W, SB_H) mipmapLevel:0];
    return !memcmp(actual, want, sizeof actual);
}
static id<MTLBuffer> points(const float pos[3][4], const float col[4])
{
    struct point t[3];
    for (int i = 0; i < 3; i++) {
        memcpy(t[i].p, pos[i], sizeof t[i].p);
        memcpy(t[i].color, col, sizeof t[i].color);
    }
    return shared(dev, t, sizeof t);
}
static const float BIG[3][4] = { { -1, -1, 0.5, 1 }, { 3, -1, 0.5, 1 }, { -1, 3, 0.5, 1 } };
static const float RED[4] = { 1, 0, 0, 1 };

/* ---------- scissor / viewport ---------- */
static int run_scissor(const struct sb_case *c)
{
    static const float SMALL_BR[3][4] = { { 0.25, -1, 0.5, 1 }, { 1, -1, 0.5, 1 }, { 1, -0.25, 0.5, 1 } };
    MTLScissorRect r;
    const float (*tri)[4] = BIG;
    if (!strcmp(c->name, "scissor-inside"))            r = (MTLScissorRect){ 0, 0, 64, 48 };
    else if (!strcmp(c->name, "scissor-partial"))      r = (MTLScissorRect){ 20, 10, 24, 16 };
    else if (!strcmp(c->name, "scissor-excluding"))  { r = (MTLScissorRect){ 0, 0, 16, 16 }; tri = SMALL_BR; }
    else return 0;
    id<MTLFunction> vf, ff;
    if (!load_fixture(c, &vf, &ff)) return 0;
    id<MTLRenderPipelineState> ps = mkpipe(vf, ff, vdesc2(32));
    id<MTLTexture> color = target();
    if (!ps || !color) return 0;
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    id<MTLRenderCommandEncoder> e = [cmd renderCommandEncoderWithDescriptor:pass(color, nil)];
    if (!e) return 0;
    [e setRenderPipelineState:ps];
    [e setScissorRect:r];
    [e setVertexBuffer:points(tri, RED) offset:0 atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
    return submit(cmd) && verify(color, find_pix(c->expected), 0);
}
static int run_viewport(const struct sb_case *c)
{
    MTLViewport v;
    if (!strcmp(c->name, "viewport-full"))        v = (MTLViewport){ 0, 0, 64, 48, 0, 1 };
    else if (!strcmp(c->name, "viewport-subrect")) v = (MTLViewport){ 16, 12, 32, 24, 0, 1 };
    else if (!strcmp(c->name, "viewport-offset"))  v = (MTLViewport){ 8, 4, 48, 40, 0, 1 };
    else return 0;
    id<MTLFunction> vf, ff;
    if (!load_fixture(c, &vf, &ff)) return 0;
    id<MTLRenderPipelineState> ps = mkpipe(vf, ff, vdesc2(32));
    id<MTLTexture> color = target();
    if (!ps || !color) return 0;
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    id<MTLRenderCommandEncoder> e = [cmd renderCommandEncoderWithDescriptor:pass(color, nil)];
    if (!e) return 0;
    [e setRenderPipelineState:ps];
    [e setViewport:v];
    [e setVertexBuffer:points(BIG, RED) offset:0 atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
    return submit(cmd) && verify(color, find_pix(c->expected), 0);
}

/* ---------- indexed draws / base vertex ---------- */
/* One quad as 4 interleaved points: corners (-1,-1),(1,-1),(-1,1),(1,1)
 * scaled to [x0,x1]; index pattern {0,1,2, 1,3,2} per quad. */
static void quad(struct point v[4], float x0, float x1, const float col[4])
{
    const float xs[4] = { x0, x1, x0, x1 }, ys[4] = { -1, -1, 1, 1 };
    for (int i = 0; i < 4; i++) {
        v[i].p[0] = xs[i]; v[i].p[1] = ys[i]; v[i].p[2] = 0.5; v[i].p[3] = 1;
        memcpy(v[i].color, col, sizeof v[i].color);
    }
}
static const float GREEN[4] = { 0, 1, 0, 1 }, YELLOW[4] = { 1, 1, 0, 1 }, MAGENTA[4] = { 1, 0, 1, 1 };
static int draw_indexed(const struct sb_case *c, id<MTLBuffer> vb, id<MTLBuffer> ib,
                        MTLIndexType type, NSUInteger offset, NSUInteger count, NSInteger base)
{
    id<MTLFunction> vf, ff;
    if (!load_fixture(c, &vf, &ff)) return 0;
    id<MTLRenderPipelineState> ps = mkpipe(vf, ff, vdesc2(32));
    id<MTLTexture> color = target();
    if (!ps || !color || !vb || !ib) return 0;
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    id<MTLRenderCommandEncoder> e = [cmd renderCommandEncoderWithDescriptor:pass(color, nil)];
    if (!e) return 0;
    [e setRenderPipelineState:ps];
    [e setVertexBuffer:vb offset:0 atIndex:0];
    [e drawIndexedPrimitives:MTLPrimitiveTypeTriangle indexCount:count indexType:type
        indexBuffer:ib indexBufferOffset:offset instanceCount:1 baseVertex:base baseInstance:0];
    [e endEncoding];
    return submit(cmd) && verify(color, find_pix(c->expected), 0);
}
static int run_index(const struct sb_case *c)
{
    struct point ab[8];
    quad(ab + 0, -1, 0, GREEN);
    quad(ab + 4, 0, 1, YELLOW);
    id<MTLBuffer> vb = shared(dev, ab, sizeof ab);
    if (!strcmp(c->name, "index-offset-midbuffer")) {
        /* 18 u16: the magenta quad's 6 indices (12 bytes) sit in front
         * and are skipped by the offset; they are never fetched. */
        const uint16_t idx[18] = { 0,1,2,1,3,2, 0,1,2,1,3,2, 4,5,6,5,7,6 };
        return draw_indexed(c, vb, shared(dev, idx, sizeof idx),
                            MTLIndexTypeUInt16, 12, 12, 0);
    }
    if (!strcmp(c->name, "index-u32")) {
        const uint32_t idx[12] = { 0,1,2,1,3,2, 4,5,6,5,7,6 };
        return draw_indexed(c, vb, shared(dev, idx, sizeof idx),
                            MTLIndexTypeUInt32, 0, 12, 0);
    }
    if (!strcmp(c->name, "index-u16")) {
        const uint16_t idx[12] = { 0,1,2,1,3,2, 4,5,6,5,7,6 };
        return draw_indexed(c, vb, shared(dev, idx, sizeof idx),
                            MTLIndexTypeUInt16, 0, 12, 0);
    }
    return 0;
}
static int run_base_vertex(const struct sb_case *c)
{
    struct point ma[8];
    quad(ma + 0, -1, 1, MAGENTA);
    quad(ma + 4, -1, 0, GREEN);
    const uint16_t idx[6] = { 0, 1, 2, 1, 3, 2 };
    return draw_indexed(c, shared(dev, ma, sizeof ma), shared(dev, idx, sizeof idx),
                        MTLIndexTypeUInt16, 0, 6, 4);
}

/* ---------- instancing ---------- */
static int run_instancing(const struct sb_case *c)
{
    NSUInteger count;
    if (!strcmp(c->name, "instancing-count1")) count = 1;
    else if (!strcmp(c->name, "instancing-count4-divergent")) count = 4;
    else return 0;
    id<MTLFunction> vf, ff;
    if (!load_fixture(c, &vf, &ff)) return 0;
    MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor];
    vd.attributes[0].format = MTLVertexFormatFloat4; vd.attributes[0].offset = 0; vd.attributes[0].bufferIndex = 0;
    vd.layouts[0].stride = 16; vd.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
    vd.attributes[2].format = MTLVertexFormatFloat4; vd.attributes[2].offset = 0; vd.attributes[2].bufferIndex = 1;
    vd.layouts[1].stride = 16; vd.layouts[1].stepFunction = MTLVertexStepFunctionPerInstance;
    vd.layouts[1].stepRate = 1;
    id<MTLRenderPipelineState> ps = mkpipe(vf, ff, vd);
    id<MTLTexture> color = target();
    if (!ps || !color) return 0;
    static const float strip[6][4] = {
        { -1, -1, 0.5, 1 }, { -0.5, -1, 0.5, 1 }, { -1, 1, 0.5, 1 },
        { -0.5, -1, 0.5, 1 }, { -0.5, 1, 0.5, 1 }, { -1, 1, 0.5, 1 },
    };
    static const float cols[4][4] = { { 1, 0, 0, 1 }, { 0, 1, 0, 1 }, { 1, 1, 0, 1 }, { 1, 1, 1, 1 } };
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    id<MTLRenderCommandEncoder> e = [cmd renderCommandEncoderWithDescriptor:pass(color, nil)];
    if (!e) return 0;
    [e setRenderPipelineState:ps];
    [e setVertexBuffer:shared(dev, strip, sizeof strip) offset:0 atIndex:0];
    [e setVertexBuffer:shared(dev, cols, sizeof cols) offset:0 atIndex:1];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6 instanceCount:count];
    [e endEncoding];
    return submit(cmd) && verify(color, find_pix(c->expected), 0);
}

/* ---------- setBytes ---------- */
static int run_setbytes(const struct sb_case *c, const char **signal)
{
    id<MTLFunction> vf, ff;
    if (!load_fixture(c, &vf, &ff)) { *signal = "load"; return 0; }
    MTLVertexDescriptor *vd = [MTLVertexDescriptor vertexDescriptor];
    vd.attributes[0].format = MTLVertexFormatFloat4; vd.attributes[0].offset = 0; vd.attributes[0].bufferIndex = 0;
    vd.layouts[0].stride = 16; vd.layouts[0].stepFunction = MTLVertexStepFunctionPerVertex;
    id<MTLRenderPipelineState> ps = mkpipe(vf, ff, vd);
    id<MTLTexture> color = target();
    if (!color) return 0;
    if (!ps) { *signal = "pipeline"; return 0; }
    static uint8_t bytes[8192];
    NSUInteger len;
    int tol = 0;
    if (!strcmp(c->name, "setbytes-4")) {
        const uint32_t v = 0xFFFF00FF;
        memcpy(bytes, &v, 4); len = 4;
    } else if (!strcmp(c->name, "setbytes-16")) {
        const float t[4] = { 0.25f, 0.5f, 0.75f, 1.0f };
        memcpy(bytes, t, 16); len = 16; tol = 1;
    } else if (!strcmp(c->name, "setbytes-4096") ||
               !strcmp(c->name, "setbytes-over-max-refused")) {
        const float cyan[4] = { 0, 1, 1, 1 };
        memset(bytes, 0, sizeof bytes);
        memcpy(bytes, cyan, 16);
        len = !strcmp(c->name, "setbytes-4096") ? 4096 : 8192;
    } else return 0;
    /* Refusal case: establish the target's contents with a direct
     * CPU-side write BEFORE anything is encoded -- the same pattern as
     * the blit refusal case's 0xAA prefill (run_blit_buffers). The
     * no-effect check below compares against these exact bytes. The
     * clear colour would be an unsound reference: the clear is part of
     * this same command buffer (pass() sets MTLLoadActionClear), so a
     * buffer that fails never clears either, and a fresh target would
     * hold whatever was in memory. */
    static uint8_t pre[SB_W * SB_H * 4];
    if (c->refuse) {
        memset(pre, 0xAA, sizeof pre);
        [color replaceRegion:MTLRegionMake2D(0, 0, SB_W, SB_H) mipmapLevel:0
                   withBytes:pre bytesPerRow:SB_W * 4];
    }
    float pos[3][4];
    memcpy(pos, BIG, sizeof pos);
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    id<MTLRenderCommandEncoder> e = [cmd renderCommandEncoderWithDescriptor:pass(color, nil)];
    if (!e) { *signal = "encoder"; return 0; }
    [e setRenderPipelineState:ps];
    [e setVertexBuffer:shared(dev, pos, sizeof pos) offset:0 atIndex:0];
    [e setVertexBytes:bytes length:len atIndex:1];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
    [cmd commit];
    [cmd waitUntilCompleted];
    if (c->refuse) {
        /* Clean refusal = an error signal AND the prefill untouched. */
        int refused = cmd.error != nil || cmd.status == MTLCommandBufferStatusError;
        *signal = refused ? "error" : "none";
        return refused && verify_bytes(color, pre);
    }
    if (cmd.error || cmd.status != MTLCommandBufferStatusCompleted) return 0;
    return verify(color, find_pix(c->expected), tol);
}

/* ---------- blit ---------- */
static void pattern(uint8_t *dst, int n) { for (int i = 0; i < n; i++) dst[i] = (uint8_t)(i * 7 + 3); }
static int run_blit_buffers(const struct sb_case *c, const char **signal)
{
    uint8_t srcb[256], pre[256];
    pattern(srcb, 256);
    memset(pre, 0xAA, 256);
    id<MTLBuffer> src = shared(dev, srcb, 256);
    id<MTLBuffer> dst = shared(dev, pre, 256);
    if (!src || !dst) return 0;
    NSUInteger soff = 0, doff = 0, size = 256;
    if (!strcmp(c->name, "blit-buffer-full")) { soff = 0; doff = 0; size = 256; }
    else if (!strcmp(c->name, "blit-buffer-src-offset")) { soff = 16; size = 64; }
    else if (!strcmp(c->name, "blit-buffer-dst-offset")) { doff = 32; size = 64; }
    else if (!strcmp(c->name, "blit-oversize-refused")) { size = 512; }
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    id<MTLBlitCommandEncoder> e = [cmd blitCommandEncoder];
    if (!e) { *signal = "encoder"; return 0; }
    [e copyFromBuffer:src sourceOffset:soff toBuffer:dst destinationOffset:doff size:size];
    [e endEncoding];
    [cmd commit];
    [cmd waitUntilCompleted];
    if (c->refuse) {
        int refused = cmd.error != nil || cmd.status == MTLCommandBufferStatusError;
        *signal = refused ? "error" : "none";
        return refused && !memcmp(dst.contents, pre, 256);
    }
    if (cmd.error || cmd.status != MTLCommandBufferStatusCompleted) return 0;
    uint8_t want[256];
    buf_fn ref = find_buf(c->expected);
    if (!ref) return 0;
    ref(want);
    return !memcmp(dst.contents, want, 256);
}
static int run_blit_texture_subrect(const struct sb_case *c)
{
    id<MTLTexture> src = image2d(dev, MTLPixelFormatRGBA8Unorm, 16, 16, MTLTextureUsageShaderRead);
    id<MTLTexture> dst = image2d(dev, MTLPixelFormatRGBA8Unorm, 16, 16, MTLTextureUsageShaderRead);
    if (!src || !dst) return 0;
    uint8_t spix[16 * 16 * 4], dpix[16 * 16 * 4];
    sb_tex_pattern(spix);
    for (int i = 0; i < 16 * 16; i++) { dpix[4*i] = 9; dpix[4*i+1] = 9; dpix[4*i+2] = 9; dpix[4*i+3] = 255; }
    [src replaceRegion:MTLRegionMake2D(0, 0, 16, 16) mipmapLevel:0 withBytes:spix bytesPerRow:64];
    [dst replaceRegion:MTLRegionMake2D(0, 0, 16, 16) mipmapLevel:0 withBytes:dpix bytesPerRow:64];
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    id<MTLBlitCommandEncoder> e = [cmd blitCommandEncoder];
    if (!e) return 0;
    [e copyFromTexture:src sourceSlice:0 sourceLevel:0
        sourceOrigin:MTLOriginMake(4, 4, 0) sourceSize:MTLSizeMake(8, 8, 1)
        toTexture:dst destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(2, 3, 0)];
    [e endEncoding];
    if (!submit(cmd)) return 0;
    uint8_t got[16 * 16 * 4], want[16 * 16 * 4];
    [dst getBytes:got bytesPerRow:64 fromRegion:MTLRegionMake2D(0, 0, 16, 16) mipmapLevel:0];
    buf_fn ref = find_buf(c->expected);
    if (!ref) return 0;
    ref(want);
    return !memcmp(got, want, sizeof got);
}
static int run_blit_buffer_to_texture(const struct sb_case *c)
{
    uint8_t buf[40 * 4];
    for (int i = 0; i < (int)sizeof buf; i++) buf[i] = 0xEE;
    for (int y = 0; y < 4; y++) for (int x = 0; x < 8; x++) {
        uint8_t *p = buf + y * 40 + x * 4;
        p[0] = (uint8_t)(x * 32); p[1] = (uint8_t)(y * 64); p[2] = 77; p[3] = 255;
    }
    id<MTLBuffer> src = shared(dev, buf, sizeof buf);
    id<MTLTexture> dst = image2d(dev, MTLPixelFormatRGBA8Unorm, 8, 4, MTLTextureUsageShaderRead);
    if (!src || !dst) return 0;
    id<MTLCommandBuffer> cmd = [queue commandBuffer];
    id<MTLBlitCommandEncoder> e = [cmd blitCommandEncoder];
    if (!e) return 0;
    [e copyFromBuffer:src sourceOffset:0 sourceBytesPerRow:40 sourceBytesPerImage:40 * 4
        sourceSize:MTLSizeMake(8, 4, 1) toTexture:dst destinationSlice:0
        destinationLevel:0 destinationOrigin:MTLOriginMake(0, 0, 0)];
    [e endEncoding];
    if (!submit(cmd)) return 0;
    uint8_t got[8 * 4 * 4], want[8 * 4 * 4];
    [dst getBytes:got bytesPerRow:32 fromRegion:MTLRegionMake2D(0, 0, 8, 4) mipmapLevel:0];
    buf_fn ref = find_buf(c->expected);
    if (!ref) return 0;
    ref(want);
    return !memcmp(got, want, sizeof got);
}
static int run_blit(const struct sb_case *c, const char **signal)
{
    if (!strcmp(c->name, "blit-texture-subrect"))
        return run_blit_texture_subrect(c);
    if (!strcmp(c->name, "blit-buffer-to-texture-padded"))
        return run_blit_buffer_to_texture(c);
    return run_blit_buffers(c, signal);
}

/* ---------- main ---------- */
int main(int argc, char **argv)
{
    @autoreleasepool {
        if (argc > 1) dir = [NSString stringWithUTF8String:argv[1]];
        if (!load_manifest()) { printf("{\"test\":\"manifest\",\"pass\":false}\n"); return 1; }
        dev = TVKMetalCreateDevice();
        queue = [dev newCommandQueue];
        if (!dev || !queue) { printf("{\"test\":\"device\",\"pass\":false}\n"); return 1; }
        int failed = 0;
        for (int k = 0; k < case_count; k++) {
            const struct sb_case *c = &cases[k];
            int ok = 0;
            const char *signal = "none";
            @autoreleasepool {
                @try {
                    if (!strcmp(c->category, "scissor")) ok = run_scissor(c);
                    else if (!strcmp(c->category, "viewport")) ok = run_viewport(c);
                    else if (!strcmp(c->category, "index")) ok = run_index(c);
                    else if (!strcmp(c->category, "base-vertex")) ok = run_base_vertex(c);
                    else if (!strcmp(c->category, "instancing")) ok = run_instancing(c);
                    else if (!strcmp(c->category, "setbytes")) ok = run_setbytes(c, &signal);
                    else if (!strcmp(c->category, "blit")) ok = run_blit(c, &signal);
                } @catch (NSException *ex) {
                    /* In both refusal cases the offending call
                     * (setVertexBytes / copyFromBuffer) precedes any
                     * draw or copy, so an encode-time exception means
                     * nothing took effect and the command buffer is
                     * never committed: the exception IS the refusal.
                     * For every other case an exception is a failure. */
                    signal = "exception";
                    ok = c->refuse;
                    fprintf(stderr, "%s: exception %s\n", c->name, ex.name.UTF8String);
                }
            }
            if (c->refuse)
                printf("{\"test\":\"%s\",\"pass\":%s,\"expect\":\"refusal\",\"refused\":%s,\"signal\":\"%s\"}\n",
                       c->name, ok ? "true" : "false", ok ? "true" : "false", signal);
            else
                printf("{\"test\":\"%s\",\"pass\":%s}\n", c->name, ok ? "true" : "false");
            fflush(stdout);
            if (!ok) failed++;
        }
        fprintf(stderr, "%d cases, %d failed\n", case_count, failed);
        return failed ? 1 : 0;
    }
}
