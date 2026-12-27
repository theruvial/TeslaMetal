#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Generator for the pixel cases (piece 3, the case families:
blend, colour write mask, depth compare, sampler, vertex formats, cull).

Emits, next to this script:
  cases.inc        - C table consumed by cases.m (runner) and refcheck.c
  manifest.jsonl   - one JSON line per case
  fixtures/vfmt_*.ll / .metal - one AIR fixture per distinct shader shape
The CPU reference (ref3.h) and the runner (cases.m) are hand-written and
are NOT regenerated; this script only produces data and shader fixtures.
Enum values are the public macOS 12 SDK values (Metal.framework headers,
read on Misty 2026-12-27)."""
import json, struct, sys
from pathlib import Path

OUT = Path(__file__).resolve().parent
FIX = OUT / "fixtures"
FIX.mkdir(exist_ok=True)

cases = []          # dicts: name, family, refuse, i[10], f[16], data(bytes|None), varies, ref
def add(name, family, varies, ref, i=(), f=(), data=None, refuse=0):
    assert all(c["name"] != name for c in cases), f"dup {name}"
    ii = list(i) + [0] * (10 - len(i))
    ff = list(f) + [0.0] * (16 - len(f))
    cases.append(dict(name=name, family=family, varies=varies, ref=ref,
                      i=ii, f=ff, data=data, refuse=refuse))

# ---------------------------------------------------------------- enums
BLEND_FACTORS = ["Zero","One","SourceColor","OneMinusSourceColor","SourceAlpha",
    "OneMinusSourceAlpha","DestinationColor","OneMinusDestinationColor",
    "DestinationAlpha","OneMinusDestinationAlpha","SourceAlphaSaturated",
    "BlendColor","OneMinusBlendColor","BlendAlpha","OneMinusBlendAlpha",
    "Source1Color","OneMinusSource1Color","Source1Alpha","OneMinusSource1Alpha"]
BLEND_OPS = ["Add","Subtract","ReverseSubtract","Min","Max"]
COMPARE = ["Never","Less","Equal","LessEqual","Greater","NotEqual","GreaterEqual","Always"]
ADDR = ["ClampToEdge","MirrorClampToEdge","Repeat","MirrorRepeat","ClampToZero","ClampToBorderColor"]

SRC = (0.8, 0.3, 0.5, 0.6)     # drawn colour
DST = (0.25, 0.5, 0.75, 0.4)   # clear colour (destination)
BC  = (0.1, 0.9, 0.35, 0.55)   # blend colour constant

# ---------------------------------------------------------------- blend
# i: srcRGB,dstRGB,srcA,dstA,opRGB,opA,enabled ; f: src[4], dst[4], blendconst[4]
for k, name in enumerate(BLEND_FACTORS[:15]):
    add(f"blend_src_{name}", "FAM_BLEND",
        f"sourceRGBBlendFactor={name}, destination=Zero, op=Add",
        "ref3.h:blend_expected",
        i=(k, 0, 1, 0, 0, 0, 1), f=SRC + DST + BC)
for k, name in enumerate(BLEND_FACTORS[:15]):
    add(f"blend_dst_{name}", "FAM_BLEND",
        f"destinationRGBBlendFactor={name}, source=Zero, op=Add",
        "ref3.h:blend_expected",
        i=(0, k, 0, 1, 0, 0, 1), f=SRC + DST + BC)
for op, nm, s, d in [(0, "Add", 1, 1), (1, "Subtract", 1, 1), (2, "ReverseSubtract", 1, 1),
                     (3, "Min", 1, 1), (4, "Max", 1, 1),
                     (3, "MinFactorsIgnored", 0, 0), (4, "MaxFactorsIgnored", 0, 0)]:
    add(f"blend_op_{nm}", "FAM_BLEND",
        f"rgbBlendOperation={BLEND_OPS[op]}, factors source={BLEND_FACTORS[s]} destination={BLEND_FACTORS[d]}",
        "ref3.h:blend_expected",
        i=(s, d, s, d, op, op, 1), f=SRC + DST + BC)
add("blend_alpha_separate", "FAM_BLEND",
    "RGB factors SourceAlpha/OneMinusSourceAlpha, alpha factors DestinationAlpha/OneMinusDestinationAlpha",
    "ref3.h:blend_expected", i=(4, 5, 8, 9, 0, 0, 1), f=SRC + DST + BC)
add("blend_alpha_saturated", "FAM_BLEND",
    "sourceAlphaBlendFactor=SourceAlphaSaturated (alpha factor is 1 by definition), destinationAlpha=Zero",
    "ref3.h:blend_expected", i=(1, 0, 10, 0, 0, 0, 1), f=SRC + DST + BC)
add("blend_alpha_blendcolor", "FAM_BLEND",
    "alpha factors BlendAlpha/OneMinusBlendAlpha (alpha component of the blend colour)",
    "ref3.h:blend_expected", i=(1, 0, 13, 14, 0, 0, 1), f=SRC + DST + BC)
for k in (15, 16, 17, 18):
    slot = ["sourceRGBBlendFactor", "destinationRGBBlendFactor",
            "sourceAlphaBlendFactor", "destinationAlphaBlendFactor"][k - 15]
    ii = [1, 0, 1, 0, 0, 0, 1]; ii[k - 15] = k
    add(f"blend_dual_{BLEND_FACTORS[k]}", "FAM_BLEND",
        f"{slot}={BLEND_FACTORS[k]} (dual-source factor)",
        "TVKMetal.m renderState: factor() LUT has 15 entries, >=15 -> VK_BLEND_FACTOR_MAX_ENUM -> refuse dual-source blending",
        i=tuple(ii), f=SRC + DST + BC, refuse=1)  # REF_PIPELINE
add("blend_disabled", "FAM_BLEND", "blendingEnabled=NO, result is the source colour",
    "ref3.h:blend_expected", i=(0, 0, 0, 0, 0, 0, 0), f=SRC + DST + BC)

# ---------------------------------------------------------------- mask
# MTLColorWriteMask bits: Red=8, Green=4, Blue=2, Alpha=1 (MTLRenderPipeline.h)
MASKS = [(15, "All"), (0, "None"), (8, "Red"), (4, "Green"), (2, "Blue"), (1, "Alpha"),
         (12, "RedGreen"), (3, "BlueAlpha"), (14, "RedGreenBlue"), (7, "GreenBlueAlpha")]
MSRC, MDST = (0.9, 0.8, 0.7, 0.6), (0.1, 0.2, 0.3, 0.4)
for v, nm in MASKS:
    add(f"mask_{nm}", "FAM_MASK", f"writeMask={nm} (0x{v:x}), blending off",
        "ref3.h:mask_expected", i=(v,), f=MSRC + MDST)

# ---------------------------------------------------------------- compare
# i: fn2, write2, has3, fn3 ; f: z1,z2,z3, A[4], B[4], C[4]
CA, CB, CC = (1, 0, 0, 1), (0, 1, 0, 1), (1, 1, 0, 1)
for fn, nm in enumerate(COMPARE):
    for rel, z2 in (("lt", 0.25), ("eq", 0.5), ("gt", 0.75)):
        add(f"cmp_{nm}_{rel}", "FAM_COMPARE",
            f"draw1 depth 0.5 (Always, write on); draw2 depth {z2} with compare={nm}",
            "ref3.h:compare_expected",
            i=(fn, 1, 0, 7), f=(0.5, z2, 0.0, 0.0) + CA + CB + CC)
add("cmp_write_on_reveal", "FAM_COMPARE",
    "draw2 Always at 0.25 with depthWriteEnabled=YES, then draw3 Less at 0.35: stored depth is 0.25, draw3 fails",
    "ref3.h:compare_expected", i=(7, 1, 1, 1), f=(0.5, 0.25, 0.35, 0.0) + CA + CB + CC)
add("cmp_write_off_reveal", "FAM_COMPARE",
    "draw2 Always at 0.25 with depthWriteEnabled=NO, then draw3 Less at 0.35: stored depth is still 0.5, draw3 passes",
    "ref3.h:compare_expected", i=(7, 0, 1, 1), f=(0.5, 0.25, 0.35, 0.0) + CA + CB + CC)
add("cmp_no_state", "FAM_COMPARE",
    "draw2 (Less, depth 0.75) with NO depth stencil state set: depth test disabled in this layer, draw2 wins",
    "ref3.h:compare_expected", i=(1, 0, 0, 7, 1), f=(0.5, 0.75, 0.0, 0.0) + CA + CB + CC)

# ---------------------------------------------------------------- sampler
# Texture: 4x4 RGBA8, texel (x,y) distinct in every channel.
def texel(x, y):
    return (40 + 50 * x, 30 + 50 * y, 200 - 30 * x - 20 * y, 255)
TEX4 = bytes(b for y in range(4) for x in range(4) for b in texel(x, y))
# i: sAddr,tAddr,minFilter,magFilter,mipFilter,borderColor,maxAniso,normalized,samplerCompare,mipmappedTex
# f: u0,v0,du,dv   with u(px)=u0+du*(px+0.5), v(py)=v0+dv*(py+0.5); texture is 4x4.
RANGE = (-0.75, -0.75, 2.5 / 64, 2.5 / 48)      # uv spans -0.75..1.75 on both axes
INRANGE = (0.0, 0.0, 1.0 / 64, 1.0 / 48)        # uv spans 0..1
MINIF = (-16.0, -16.0, 32.0 / 64, 32.0 / 48)    # footprint 2 texels/px -> minification
for mode, mname in ((0, "ClampToEdge"), (2, "Repeat"), (3, "MirrorRepeat"), (4, "ClampToZero")):
    for filt, fname in ((0, "Nearest"), (1, "Linear")):
        add(f"sampler_{mname}_{fname}", "FAM_SAMPLER",
            f"address s/t={mname}, min/mag={fname}, uv range -0.75..1.75 (magnification)",
            "ref3.h:sampler_expected",
            i=(mode, mode, filt, filt, 0, 0, 1, 1, 0, 0), f=RANGE, data=TEX4)
add("sampler_repeat_shift", "FAM_SAMPLER",
    "Repeat/Nearest with uv shifted by exactly +1 in u: must equal sampler_Repeat_Nearest pixel for pixel",
    "ref3.h:sampler_expected", i=(2, 2, 0, 0, 0, 0, 1, 1, 0, 0),
    f=(0.25, -0.75, 2.5 / 64, 2.5 / 48), data=TEX4)
add("sampler_inrange_Nearest", "FAM_SAMPLER",
    "ClampToEdge/Nearest, uv 0..1", "ref3.h:sampler_expected",
    i=(0, 0, 0, 0, 0, 0, 1, 1, 0, 0), f=INRANGE, data=TEX4)
add("sampler_inrange_Linear", "FAM_SAMPLER",
    "ClampToEdge/Linear, uv 0..1 (texel-centre alignment across the whole image)",
    "ref3.h:sampler_expected", i=(0, 0, 1, 1, 0, 0, 1, 1, 0, 0), f=INRANGE, data=TEX4)
add("sampler_minify_Nearest", "FAM_SAMPLER",
    "Repeat, minFilter=Nearest magFilter=Linear, uv -16..16 (footprint 2 texels/px, minification, single level)",
    "ref3.h:sampler_expected", i=(2, 2, 0, 1, 0, 0, 1, 1, 0, 0), f=MINIF, data=TEX4)
add("sampler_minify_Linear", "FAM_SAMPLER",
    "Repeat, minFilter=Linear magFilter=Nearest, uv -16..16 (footprint 2 texels/px, minification, single level)",
    "ref3.h:sampler_expected", i=(2, 2, 1, 0, 0, 0, 1, 1, 0, 0), f=MINIF, data=TEX4)
# sampler refusals (creation returns nil in this layer)
add("sampler_refuse_MirrorClampToEdge", "FAM_SAMPLER",
    "sAddressMode=MirrorClampToEdge: no Vulkan equal in this layer's mode() table",
    "TVKMetal.m mode(): MirrorClampToEdge -> VK_SAMPLER_ADDRESS_MODE_MAX_ENUM -> refuse unsupported sampler",
    i=(1, 0, 0, 0, 0, 0, 1, 1, 0, 0), f=INRANGE, data=TEX4, refuse=2)  # REF_SAMPLER
for bc, bname in ((0, "TransparentBlack"), (1, "OpaqueBlack"), (2, "OpaqueWhite")):
    add(f"sampler_refuse_BorderColor_{bname}", "FAM_SAMPLER",
        f"address=ClampToBorderColor, borderColor={bname}: not in this layer's mode() table",
        "TVKMetal.m mode(): ClampToBorderColor -> VK_SAMPLER_ADDRESS_MODE_MAX_ENUM -> refuse unsupported sampler",
        i=(5, 5, 0, 0, 0, bc, 1, 1, 0, 0), f=INRANGE, data=TEX4, refuse=2)
for mf, mname in ((1, "Nearest"), (2, "Linear")):
    add(f"sampler_refuse_MipFilter_{mname}", "FAM_SAMPLER",
        f"mipFilter={mname}: layer refuses any nonzero mipFilter (single-level textures)",
        "TVKMetal.m samplerState(): if(d.mipFilter) refuse unsupported sampler",
        i=(0, 0, 0, 0, mf, 0, 1, 1, 0, 0), f=INRANGE, data=TEX4, refuse=2)
add("sampler_refuse_Anisotropy", "FAM_SAMPLER",
    "maxAnisotropy=4: layer requires maxAnisotropy==1",
    "TVKMetal.m samplerState(): if(d.maxAnisotropy!=1) refuse unsupported sampler",
    i=(0, 0, 0, 0, 0, 0, 4, 1, 0, 0), f=INRANGE, data=TEX4, refuse=2)
add("sampler_refuse_Unnormalized", "FAM_SAMPLER",
    "normalizedCoordinates=NO: layer requires normalized coordinates",
    "TVKMetal.m samplerState(): if(!d.normalizedCoordinates) refuse unsupported sampler",
    i=(0, 0, 0, 0, 0, 0, 1, 0, 0, 0), f=INRANGE, data=TEX4, refuse=2)
add("sampler_refuse_Compare", "FAM_SAMPLER",
    "sampler compareFunction=Less: layer requires MTLCompareFunctionNever",
    "TVKMetal.m samplerState(): if(d.compareFunction!=MTLCompareFunctionNever) refuse unsupported sampler",
    i=(0, 0, 0, 0, 0, 0, 1, 1, 1, 0), f=INRANGE, data=TEX4, refuse=2)
add("sampler_refuse_MipmappedTexture", "FAM_SAMPLER",
    "texture descriptor mipmapped (4x4 -> 3 levels): layer accepts single-level textures only",
    "TVKMetal.m texture(): d.mipmapLevelCount!=1 -> refuse only single-level 2D",
    i=(0, 0, 0, 0, 0, 0, 1, 1, 0, 1), f=INRANGE, data=TEX4, refuse=3)  # REF_TEXTURE

# ---------------------------------------------------------------- cull
# i: cullMode (0 None,1 Front,2 Back), winding (0 Clockwise,1 CounterClockwise), order (0 CCW verts,1 CW)
TRI = (0.2, 0.9, 0.4, 1.0)
CLR = (0.0, 0.0, 1.0, 1.0)
for order, oname in ((0, "ccw"), (1, "cw")):
    for cull, cname in ((0, "None"), (1, "Front"), (2, "Back")):
        for wind, wname in ((0, "Clockwise"), (1, "CounterClockwise")):
            add(f"cull_{oname}_{cname}_{wname}", "FAM_CULL",
                f"triangle wound {oname.upper()} in NDC, cullMode={cname}, frontFacingWinding={wname}",
                "ref3.h:cull_expected",
                i=(cull, wind, order), f=TRI + CLR)

# ---------------------------------------------------------------- vertex formats
# (value, name, kind, components). kind drives packing here and decoding in
# ref3.h; both are written from the public format layouts, independently.
VFMT = [
    (1,"UChar2","u8",2),(2,"UChar3","u8",3),(3,"UChar4","u8",4),
    (4,"Char2","s8",2),(5,"Char3","s8",3),(6,"Char4","s8",4),
    (7,"UChar2Normalized","un8",2),(8,"UChar3Normalized","un8",3),(9,"UChar4Normalized","un8",4),
    (10,"Char2Normalized","sn8",2),(11,"Char3Normalized","sn8",3),(12,"Char4Normalized","sn8",4),
    (13,"UShort2","u16",2),(14,"UShort3","u16",3),(15,"UShort4","u16",4),
    (16,"Short2","s16",2),(17,"Short3","s16",3),(18,"Short4","s16",4),
    (19,"UShort2Normalized","un16",2),(20,"UShort3Normalized","un16",3),(21,"UShort4Normalized","un16",4),
    (22,"Short2Normalized","sn16",2),(23,"Short3Normalized","sn16",3),(24,"Short4Normalized","sn16",4),
    (25,"Half2","h",2),(26,"Half3","h",3),(27,"Half4","h",4),
    (28,"Float","f",1),(29,"Float2","f",2),(30,"Float3","f",3),(31,"Float4","f",4),
    (32,"Int","s32",1),(33,"Int2","s32",2),(34,"Int3","s32",3),(35,"Int4","s32",4),
    (36,"UInt","u32",1),(37,"UInt2","u32",2),(38,"UInt3","u32",3),(39,"UInt4","u32",4),
    (40,"Int1010102Normalized","pkf",4),(41,"UInt1010102Normalized","pku",4),
    (42,"UChar4Normalized_BGRA","bgra",4),
    (45,"UChar","u8",1),(46,"Char","s8",1),(47,"UCharNormalized","un8",1),(48,"CharNormalized","sn8",1),
    (49,"UShort","u16",1),(50,"Short","s16",1),(51,"UShortNormalized","un16",1),
    (52,"ShortNormalized","sn16",1),(53,"Half","h",1),
]
BASEVALS = {
    "u8": (200,100,50,255), "u16": (200,100,50,255), "u32": (200,100,50,255),
    "s8": (-128,-64,0,127), "s16": (-128,-64,0,127), "s32": (-128,-64,0,127),
    "un8": (0,85,170,255), "sn8": (0,42,84,127),
    "un16": (0,21845,43690,65535), "sn16": (0,10922,21845,32767),
    "h": (0.0,0.25,0.5,1.0), "f": (0.0,0.375,0.625,1.0),
    "bgra": (10,100,200,255),  # memory bytes B,G,R,A
}
POS = [(-0.75,0.75,0.5,1.0),(0.75,0.75,0.5,1.0),(-0.75,-0.75,0.5,1.0)]
def pack_attr(kind, vals):
    if kind in ("u8","un8","bgra"): return bytes(vals)
    if kind in ("s8","sn8"): return struct.pack(f"<{len(vals)}b", *vals)
    if kind in ("u16","un16"): return struct.pack(f"<{len(vals)}H", *vals)
    if kind in ("s16","sn16"): return struct.pack(f"<{len(vals)}h", *vals)
    if kind in ("u32",): return struct.pack(f"<{len(vals)}I", *vals)
    if kind in ("s32",): return struct.pack(f"<{len(vals)}i", *vals)
    if kind == "h": return struct.pack(f"<{len(vals)}e", *vals)
    if kind == "f": return struct.pack(f"<{len(vals)}f", *vals)
    if kind in ("pkf","pku"):
        r,g,b,a = vals; return struct.pack("<I", r | (g<<10) | (b<<20) | (a<<30))
    raise ValueError(kind)
def shape_of(kind, count):
    if kind in ("f","un8","sn8","un16","sn16","bgra","pkf"): return ("f", count)
    if kind == "h": return ("h", count)
    if kind == "pku": return ("pku", 4)
    return (kind, count)   # u8,u16,u32,s8,s16,s32 keep their width
for value, name, kind, count in VFMT:
    if kind in ("pkf","pku"): base = (512,256,128,2)
    else: base = BASEVALS[kind]
    blob = bytearray()
    for k in range(3):
        blob += struct.pack("<4f", *POS[k])
        vals = [base[(j + k) % count] for j in range(count)] if kind not in ("pkf","pku") else base
        attr = pack_attr(kind, vals)
        # Metal requires the vertex layout stride to be a multiple of
        # 4 bytes, so the attribute slot is zero-padded up to a
        # multiple of 4 (16 + padded slot = the stride; attribute
        # offset stays 16). ref3.h's vfmt_stride() and the runner's
        # data_len/3 use the same padded stride; the decoded values
        # are unchanged. See the fix-5 section of status-piece3.md.
        attr += bytes((-len(attr)) % 4)
        blob += attr
    shp = shape_of(kind, count)
    add(f"vfmt_{name}", "FAM_VFMT",
        f"attribute(1) format=MTLVertexFormat{name}; three vertices carry rotated component values; "
        f"shader fixture vfmt_{shp[0]}_{shp[1]} converts to float4",
        "ref3.h:vfmt_expected",
        i=(value,), f=(0.0,0.0,1.0,1.0), data=bytes(blob))

# ---------------------------------------------------------------- fixtures for vfmt shapes
MSL = {"f":"float","h":"half","u8":"uchar","u16":"ushort","u32":"uint",
       "s8":"char","s16":"short","s32":"int","pku":"float"}
IR = {"f":("float","float"),"h":("half","half"),"u8":("i8","i8"),"u16":("i16","i16"),
      "u32":("i32","i32"),"s8":("i8","i8"),"s16":("i16","i16"),"s32":("i32","i32"),"pku":("float","float")}
def vec(t, n): return t if n == 1 else f"<{n} x {t}>"
def fconst(x): return f"{x:.6f}" if x != int(x) else f"{int(x)}.0"
def splat(x, n):
    # scalar ops take a bare constant (fdiv float %w, 255.0); vector ops
    # take a typed splat (<float 255.0, float 255.0>)
    return x.split(" ", 1)[1] if n == 1 else "<" + ", ".join([x] * n) + ">"
def shape_fixture(base, count):
    stem = f"vfmt_{base}_{count}"
    msl_t = MSL[base] + ("" if count == 1 else str(count))
    ir_t = vec(IR[base][0], count)
    ft = vec("float", count)
    body = []
    # convert %a to %v, a float value of the same arity
    if base == "f":
        conv = "%a"
    elif base == "h":
        body.append(f"  %v = fpext {ir_t} %a to {ft}")
        conv = "%v"
    elif base in ("u8", "u16", "u32"):
        body.append(f"  %w = uitofp {ir_t} %a to {ft}")
        body.append(f"  %v = fdiv {ft} %w, {splat('float 255.0', count)}")
        conv = "%v"
    elif base in ("s8", "s16", "s32"):
        body.append(f"  %w = sitofp {ir_t} %a to {ft}")
        body.append(f"  %x = fadd {ft} %w, {splat('float 128.0', count)}")
        body.append(f"  %v = fdiv {ft} %x, {splat('float 255.0', count)}")
        conv = "%v"
    elif base == "pku":
        # UInt1010102Normalized is a normalised format: the vertex
        # fetch converts it, and the shader receives float4 - a uint4
        # attribute declaration never sees the packed word. The
        # fixture therefore takes float4 and passes it through; the
        # unsigned /1023, /3 decode of the packed word lives in the
        # reference (ref3.h, K_PKU), which models the fetch.
        conv = "%a"
    # build the float4 tint, padding missing components with (0,0,0,1)
    if count == 4:
        tint = conv
    else:
        if count == 1:
            body.append(f"  %e0 = fadd float {conv}, 0.0")
        else:
            for j in range(count):
                body.append(f"  %e{j} = extractelement {ft} {conv}, i32 {j}")
        cur = "<float 0.0, float 0.0, float 0.0, float 1.0>"
        for j in range(count):
            body.append(f"  %t{j} = insertelement <4 x float> {cur}, float %e{j}, i32 {j}")
            cur = f"%t{j}"
        tint = cur
    body.append("  %o0 = insertvalue <{ <4 x float>, <4 x float> }> undef, <4 x float> %p, 0")
    body.append(f"  %o1 = insertvalue <{{ <4 x float>, <4 x float> }}> %o0, <4 x float> {tint}, 1")
    body.append("  ret <{ <4 x float>, <4 x float> }> %o1")
    ll = f"""source_filename = "{stem}.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{{!44}}
!air.language_version = !{{!45}}
!44 = !{{i32 2, i32 8, i32 0}}
!45 = !{{!"Metal", i32 4, i32 0, i32 0}}
!air.vertex = !{{!0}}
!0 = !{{ptr @vfmt_v, !1, !4}}
!1 = !{{!2, !3}}
!2 = !{{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}}
!3 = !{{!"air.vertex_output", !"user(tint)", !"air.arg_type_name", !"float4", !"air.arg_name", !"tint"}}
!4 = !{{!5, !6}}
!5 = !{{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"p"}}
!6 = !{{i32 1, !"air.vertex_input", !"air.location_index", i32 1, i32 1, !"air.arg_type_name", !"{msl_t}", !"air.arg_name", !"a"}}
define <{{ <4 x float>, <4 x float> }}> @vfmt_v(<4 x float> %p, {ir_t} %a) {{
{chr(10).join(body)}
}}
"""
    (FIX / f"{stem}.ll").write_text(ll)
    if base == "f": expr = {1:"float4(a, 0.0, 0.0, 1.0)",2:"float4(a, 0.0, 1.0)",3:"float4(a, 1.0)",4:"a"}[count]
    elif base == "h": expr = {1:"float4(float(a), 0.0, 0.0, 1.0)",2:"float4(float2(a), 0.0, 1.0)",3:"float4(float3(a), 1.0)",4:"float4(a)"}[count]
    elif base in ("u8","u16","u32","s8","s16","s32"):
        adj = "+128.0" if base.startswith("s") else ""
        if count == 1:
            expr = f"float4((float(a){adj})/255.0, 0.0, 0.0, 1.0)"
        else:
            cs = ",".join(f"(float(a.{c}){adj})/255.0" for c in "xyzw"[:count])
            expr = f"float4({cs}" + ("" if count == 4 else ", 0.0" * (3 - count) + ", 1.0") + ")"
    else: expr = "a"   # pku: fetch already converted to float4 (see shape_fixture)
    (FIX / f"{stem}.metal").write_text(f"""// SPDX-License-Identifier: MIT
// Matching Metal source for {stem}.ll (hand-written AIR, assembled with llvm-as).
#include <metal_stdlib>
using namespace metal;
struct Out {{ float4 pos [[position]]; float4 tint [[user(tint)]]; }};
vertex Out vfmt_v(float4 p [[attribute(0)]], {msl_t} a [[attribute(1)]]) {{
    Out o; o.pos = p; o.tint = {expr}; return o;
}}
""")
shapes = sorted({shape_of(k, c) for _, _, k, c in VFMT})
for base, count in shapes:
    shape_fixture(base, count)

# ---------------------------------------------------------------- emit
def cbytes(b):
    return ",".join(str(x) for x in b)
blobs = {}
for c in cases:
    if c["data"] is not None:
        key = c["data"]
        if key not in blobs:
            blobs[key] = f"blob_{len(blobs)}"
with open(OUT / "cases.inc", "w") as fh:
    fh.write("/* SPDX-License-Identifier: MIT\n * GENERATED by gen_cases.py - do not edit. "
             "Case table for cases.m and refcheck.c. */\n")
    for data, nm in blobs.items():
        fh.write(f"static const uint8_t {nm}[] = {{{cbytes(data)}}};\n")
    fh.write("static const struct tvk_case tvk_cases[] = {\n")
    for c in cases:
        ii = ",".join(str(x) for x in c["i"])
        ff = ",".join(repr(float(x)) for x in c["f"])
        dn = blobs[c["data"]] if c["data"] is not None else "NULL"
        dl = len(c["data"]) if c["data"] is not None else 0
        fh.write(f'  {{"{c["name"]}", {c["family"]}, {c["refuse"]}, {{{ii}}}, {{{ff}}}, {dn}, {dl}}},\n')
    fh.write("};\n")
    fh.write(f"static const unsigned tvk_case_count = {len(cases)};\n")
REFUSE_AT = {0: None, 1: "pipeline", 2: "sampler", 3: "texture"}
FAMNAME = {"FAM_BLEND": "blend", "FAM_MASK": "mask", "FAM_COMPARE": "compare",
           "FAM_SAMPLER": "sampler", "FAM_VFMT": "vfmt", "FAM_CULL": "cull"}
with open(OUT / "manifest.jsonl", "w") as fh:
    for c in cases:
        fh.write(json.dumps({
            "test": c["name"], "family": FAMNAME[c["family"]], "varies": c["varies"],
            "expect": "refuse" if c["refuse"] else "pixels",
            "refuse_at": REFUSE_AT[c["refuse"]], "reference": c["ref"],
        }) + "\n")
# shared shader sources beside the shared fixtures (flat/color/texture .ll
# are copied from metal/tests, same MIT project sources)
(OUT / "fixtures" / "shaders.metal").write_text("""// SPDX-License-Identifier: MIT
// Source equivalents for the shared fixtures flat.ll, color.ll, texture.ll
// (copied from metal/tests/scene.metal, same project).
#include <metal_stdlib>
using namespace metal;
struct In { float4 p [[attribute(0)]]; float4 c [[attribute(1)]]; };
struct Out { float4 pos [[position]]; float4 tint [[user(tint)]]; };
vertex Out flat_v(In v [[stage_in]]) { return {v.p, v.c}; }
fragment float4 color_f(Out v [[stage_in]]) { return v.tint; }
fragment float4 texture_f(Out v [[stage_in]], texture2d<float> tex [[texture(0)]],
                          sampler s [[sampler(0)]]) {
    return tex.sample(s, v.tint.xy);
}
""")
from collections import Counter
counts = Counter(FAMNAME[c["family"]] for c in cases)
refusals = sum(1 for c in cases if c["refuse"])
print("cases:", len(cases), dict(counts), "refusals:", refusals)
for line in open(OUT / "manifest.jsonl"):
    json.loads(line)
print("manifest.jsonl: all lines parse")
