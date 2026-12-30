#ifndef TVK_M2V_H
#define TVK_M2V_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct TVKLib TVKLib;
typedef struct TVKPipe TVKPipe;
typedef struct {
    const char *name, *reflection; /* UTF-8, JSON */
    uint32_t stage; /* 1 vertex, 2 fragment, 3 kernel, 5 visible, 0 other */
} TVKFn;
typedef struct {
    uint32_t format, offset, buffer; /* MTLVertexFormat, zero for unused */
} TVKAttr;
typedef struct {
    uint32_t stride, step, rate; /* MTLVertexStepFunction */
} TVKLayout;
typedef struct {
    uint32_t color, depth; /* MTLPixelFormat */
    TVKAttr attributes[31];
    TVKLayout layouts[31];
} TVKRender;
typedef struct {
    const uint32_t *words;
    size_t bytes;
    const char *entry;
} TVKStage;
typedef struct {
    uint32_t binding, buffer, stride, rate;
} TVKVertexBinding;
typedef struct {
    uint32_t location, binding, format, offset;
} TVKVertexAttr;
typedef struct {
    uint32_t set, binding, type, count, stages, buffer; /* buffer = UINT32_MAX for heap */
} TVKBinding;
typedef struct {
    uint32_t stages, offset, size;
} TVKRange;
enum { TVK_ADDRESS=1, TVK_TEXTURE, TVK_SAMPLER, TVK_OFFSET, TVK_LEVELS, TVK_LEVEL_BASE,
       TVK_DISPATCH, TVK_ZERO, TVK_SIZE, TVK_BOUNDS,
       TVK_ZEROS, /* address of 64 zero bytes, multiple of 16 */
       TVK_TABLE, /* address of this stage's table: minimum bytes, multiple of 16 */
       TVK_CONSTANTS, /* address of the stage's constant data, multiple of 16 */
       TVK_STORAGE_IMAGE=15, TVK_BUILTIN_SAMPLER=14, /* heap index of tvk_m2v_samplers()[index], never 0 */
       TVK_FETCHED_COLOR=16 /* heap element of the snapshot of color attachment index,
                               copied out of the attachment before the draw */ };
/* Set in TVKPush.offset when the value goes into the stage's table instead of the push block. */
#define TVK_IN_TABLE 0x80000000u
typedef struct {
    uint32_t stages, offset, size, kind, index, alignment, minimum; /* minimum=0 if dynamic */
} TVKPush;
typedef struct {
    uint32_t id, kind; /* 1,2,3 = local X,Y,Z; 4 = X*Y*Z, 36 = MultiRegion */
} TVKSpec;
typedef struct {
    TVKStage vertex, fragment, compute;
    size_t nvb, nva, nbinding, nrange, npush, nspec;
    const TVKVertexBinding *vb;
    const TVKVertexAttr *va;
    const TVKBinding *bindings;
    const TVKRange *ranges;
    const TVKPush *push;
    const TVKSpec *spec;
    const char *json; /* layout, interface, vertex_input, dependencies, stages */
} TVKOutput;
/* All error arguments must have 1024 writable bytes, or be NULL.
 * Returned views are borrowed until the corresponding free. Length limit 16 MiB.
 * Use live handles and do not race with free. */
uint32_t tvk_m2v_abi(void);
TVKLib *tvk_m2v_open(const void *, size_t, char *error);
size_t tvk_m2v_count(const TVKLib *);
const TVKFn *tvk_m2v_function(const TVKLib *, size_t index);
void tvk_m2v_close(TVKLib *);
TVKPipe *tvk_m2v_render(const TVKLib *v, size_t vi, const TVKLib *f, size_t fi,
                        const TVKRender *, char *error);
TVKPipe *tvk_m2v_compute(const TVKLib *, size_t index, char *error);
const TVKOutput *tvk_m2v_output(const TVKPipe *);
/* One [[function_constant]] value. name decides when it is not NULL, else index.
 * type is an MTLDataType, bytes is copied during the call. */
typedef struct {
    const char *name;
    const void *bytes;
    uint32_t index, type, size;
} TVKConstant;
/* limits receives maximum group size, SIMD width and static shared bytes.
 * Specialization kind 5+i is the byte length of threadgroup argument i. */
TVKPipe *tvk_m2v_compute_constants(const TVKLib *, size_t, const TVKConstant *, size_t,
                                   uint32_t limits[3], char *error);
/* tvk_m2v_render with values for the function constants of each stage. */
TVKPipe *tvk_m2v_render_constants(const TVKLib *v, size_t vi, const TVKConstant *vc, size_t nvc,
                                  const TVKLib *f, size_t fi, const TVKConstant *fc, size_t nfc,
                                  const TVKRender *, char *error);
/* A sampler written inside a shader, in Vulkan's values. compare is UINT32_MAX without one. */
typedef struct {
    uint32_t mag, min, mip, u, v, w, border, compare;
    float low, high;
} TVKSamplerDesc;
const TVKSamplerDesc *tvk_m2v_samplers(const TVKPipe *, size_t *count);
/* Constant data of a stage (TVKPush.stages), borrowed until free. NULL without any. */
const void *tvk_m2v_constant_data(const TVKPipe *, uint32_t stage, size_t *bytes);
/* Optional array of eight MTLPixelFormats replaces color. Zero leaves a hole. */
TVKPipe *tvk_m2v_render_targets(const TVKLib *v, size_t vi, const TVKConstant *vc, size_t nvc,
                                const TVKLib *f, size_t fi, const TVKConstant *fc, size_t nfc,
                                const TVKRender *, const uint32_t formats[8], char *error);
/* Optional fill variant. Use only when every runtime fragment sampler is normalized. */
TVKPipe *tvk_m2v_normalized(const TVKPipe *original, const TVKLib *v, size_t vi, const TVKConstant *vc, size_t nvc,
                                const TVKLib *f, size_t fi, const TVKConstant *fc, size_t nfc,
                                const TVKRender *, const uint32_t formats[8], char *error);
/* One visible function of MTLLinkedFunctions, merged into the stage that names it and inlined.
 * name is MTLFunctionDescriptor.specializedName, else NULL for the function's own. */
typedef struct {
    const TVKLib *lib;
    size_t index;
    const TVKConstant *constants;
    size_t count;
    const char *name;
    uint32_t specialized, private_function;
} TVKLinked;
typedef struct {
    const TVKLinked *list;
    size_t count;
} TVKLinks;
TVKPipe *tvk_m2v_compute_linked(const TVKLib *, size_t, const TVKConstant *, size_t, const TVKLinks *,
                                uint32_t limits[3], char *error);
/* tvk_m2v_render_targets with linked functions per stage. NULL links mean none. */
TVKPipe *tvk_m2v_render_linked(const TVKLib *v, size_t vi, const TVKConstant *vc, size_t nvc, const TVKLinks *vl,
                               const TVKLib *f, size_t fi, const TVKConstant *fc, size_t nfc, const TVKLinks *fl,
                               const TVKRender *, const uint32_t formats[8], char *error);
/* Function stitching. A node argument is (0, argument of the stitched function) or
 * (1, node index). output is a node index, or -1. */
typedef struct {
    const TVKLib *lib;
    size_t index;
} TVKStitchFn;
typedef struct {
    uint32_t kind, index;
} TVKStitchArg;
typedef struct {
    const char *function;
    const TVKStitchArg *args;
    size_t nargs;
    const uint32_t *after;
    size_t nafter;
} TVKStitchNode;
typedef struct {
    const char *name;
    const TVKStitchNode *nodes;
    size_t count;
    int64_t output;
} TVKStitchGraph;
TVKLib *tvk_m2v_stitch(const TVKStitchFn *, size_t, const TVKStitchGraph *, size_t, char *error);
void tvk_m2v_free(TVKPipe *);
#ifdef __cplusplus
}
#endif
#endif




