# SPDX-License-Identifier: MIT
# Generator for the state-blit cases: emits the .ll fixtures, state.metal
# and manifest-state-blit.jsonl from the templates and the case table
# below, so fixtures, Metal source and manifest can never drift apart.
# The CPU references (reference_state_blit.h) are hand-written and are
# NOT generated: they must stay independent of the case table's intent.
# Run: python generate.py   (rewrites the fixtures and the manifest)
import json, pathlib
out = pathlib.Path(__file__).resolve().parent

HDR = '''source_filename = "state.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!44}
!air.language_version = !{!45}
!44 = !{i32 2, i32 8, i32 0}
!45 = !{!"Metal", i32 4, i32 0, i32 0}
'''
OUTS = '''!1 = !{!2, !3}
!2 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}
!3 = !{!"air.vertex_output", !"user(tint)", !"air.arg_type_name", !"float4", !"air.arg_name", !"tint"}'''
RET = '''  %o0 = insertvalue <{ <4 x float>, <4 x float> }> undef, <4 x float> %POS, 0
  %o1 = insertvalue <{ <4 x float>, <4 x float> }> %o0, <4 x float> %TINT, 1
  ret <{ <4 x float>, <4 x float> }> %o1'''

flat = HDR + '''!air.vertex = !{!0}
!0 = !{ptr @flat_v, !1, !4}
''' + OUTS + '''
!4 = !{!5, !6}
!5 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"p"}
!6 = !{i32 1, !"air.vertex_input", !"air.location_index", i32 1, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"c"}
define <{ <4 x float>, <4 x float> }> @flat_v(<4 x float> %p, <4 x float> %c) {
''' + RET.replace('%POS','%p').replace('%TINT','%c') + '\n}\n'

color = HDR + '''!air.fragment = !{!0}
!0 = !{ptr @color_f, !1, !3}
!1 = !{!2}
!2 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!3 = !{!4}
!4 = !{i32 0, !"air.fragment_input", !"user(tint)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"tint"}
define <4 x float> @color_f(<4 x float> %tint) {
  ret <4 x float> %tint
}
'''

inst = HDR + '''!air.vertex = !{!0}
!0 = !{ptr @inst_v, !1, !4}
''' + OUTS + '''
!4 = !{!5, !6, !7}
!5 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"p"}
!6 = !{i32 1, !"air.vertex_input", !"air.location_index", i32 2, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"itint"}
!7 = !{i32 2, !"air.instance_id", !"air.arg_type_name", !"uint", !"air.arg_name", !"iid"}
define <{ <4 x float>, <4 x float> }> @inst_v(<4 x float> %p, <4 x float> %itint, i32 %iid) {
  %x = extractelement <4 x float> %p, i64 0
  %f = sitofp i32 %iid to float
  %o = fmul float %f, 5.000000e-01
  %nx = fadd float %x, %o
  %np = insertelement <4 x float> %p, float %nx, i64 0
''' + RET.replace('%POS','%np').replace('%TINT','%itint') + '\n}\n'

def sb(name, argmeta, sig, body):
    return (HDR + '!air.vertex = !{!0}\n!0 = !{ptr @' + name + ', !1, !4}\n' + OUTS + '''
!4 = !{!5, !6}
!5 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"p"}
''' + argmeta + '''
define <{ <4 x float>, <4 x float> }> ''' + sig + ''' {
''' + body + '\n}\n')

sb4 = sb('sb4_v',
  '!6 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"packed"}',
  '@sb4_v(<4 x float> %p, ptr addrspace(2) %packed)',
  '''  %v = load i32, ptr addrspace(2) %packed, align 4
  %r = and i32 %v, 255
  %g0 = lshr i32 %v, 8
  %g = and i32 %g0, 255
  %b0 = lshr i32 %v, 16
  %b = and i32 %b0, 255
  %av0 = lshr i32 %v, 24
  %av = and i32 %av0, 255
  %rf = uitofp i32 %r to float
  %gf = uitofp i32 %g to float
  %bf = uitofp i32 %b to float
  %avf = uitofp i32 %av to float
  %rd = fdiv float %rf, 2.550000e+02
  %gd = fdiv float %gf, 2.550000e+02
  %bd = fdiv float %bf, 2.550000e+02
  %avd = fdiv float %avf, 2.550000e+02
  %t0 = insertelement <4 x float> undef, float %rd, i64 0
  %t1 = insertelement <4 x float> %t0, float %gd, i64 1
  %t2 = insertelement <4 x float> %t1, float %bd, i64 2
  %tint = insertelement <4 x float> %t2, float %avd, i64 3
''' + RET.replace('%POS','%p').replace('%TINT','%tint'))

sb16 = sb('sb16_v',
  '!6 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"tint"}',
  '@sb16_v(<4 x float> %p, ptr addrspace(2) %tint)',
  '''  %t = load <4 x float>, ptr addrspace(2) %tint, align 16
''' + RET.replace('%POS','%p').replace('%TINT','%t'))

# sb4096's argument is a struct (TintBlock), so its buffer metadata must
# carry air.struct_type_info describing the members, or the translator
# refuses the entry at air.arg_type_name (Claude's on-chip finding,
# 2026-12-27: 20/22 cases pass; sb4096.ll refused on exactly this).
# The layout node !7 follows the translator's own pattern: the key sits
# in the argument node after air.address_space and before
# air.arg_type_size (translator/crates/metal2vulkan/src/
# tests/argument_buffers.rs:325-326 for struct A, :446-447 for struct K),
# and each member is <offset> <size> <array len> <type name> <name>
# (metal2vulkan-air/src/abi/structs.rs:4-5 and its read() at :288-292;
# a plain member takes no suffix, cf. the Plain layout at
# argument_buffers.rs:364-365). A C array member states its ELEMENT
# size and its length (derive.rs:617-618, on array_of at :695-698):
# pad is uchar[4080] -> size 1, array len 4080, at offset 16, after
# tint (float4, offset 0, size 16, array len 0). Members sum to the
# 4096 bytes air.arg_type_size already states.
sb4096 = sb('sb4096_v',
  '!6 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.struct_type_info", !7, !"air.arg_type_size", i32 4096, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"TintBlock", !"air.arg_name", !"block"}\n!7 = !{i32 0, i32 16, i32 0, !"float4", !"tint", i32 16, i32 1, i32 4080, !"uchar", !"pad"}',
  '@sb4096_v(<4 x float> %p, ptr addrspace(2) %block)',
  '''  %t = load <4 x float>, ptr addrspace(2) %block, align 16
''' + RET.replace('%POS','%p').replace('%TINT','%t'))

metal = '''// SPDX-License-Identifier: MIT
// Metal sources for the state-blit fixtures. Generated by generate.py;
// the .ll files beside this file are the hand-written AIR equivalents,
// in the style of metal/tests/scene.metal and its fixtures.
#include <metal_stdlib>
using namespace metal;
struct In { float4 p [[attribute(0)]]; float4 c [[attribute(1)]]; };
struct Out { float4 pos [[position]]; float4 tint [[user(tint)]]; };
vertex Out flat_v(In v [[stage_in]]) { return {v.p, v.c}; }
fragment float4 color_f(Out v [[stage_in]]) { return v.tint; }
struct InstIn { float4 p [[attribute(0)]]; float4 itint [[attribute(2)]]; };
vertex Out inst_v(InstIn v [[stage_in]], uint iid [[instance_id]]) {
    Out o; o.pos = v.p; o.pos.x += 0.5f * float(iid); o.tint = v.itint; return o;
}
vertex Out sb4_v(float4 p [[attribute(0)]], constant uint &packed [[buffer(1)]]) {
    float4 t = float4(float(packed & 255u), float((packed >> 8) & 255u),
                      float((packed >> 16) & 255u), float((packed >> 24) & 255u)) / 255.0f;
    return {p, t};
}
vertex Out sb16_v(float4 p [[attribute(0)]], constant float4 &tint [[buffer(1)]]) {
    return {p, tint};
}
struct TintBlock { float4 tint; uchar pad[4080]; };
vertex Out sb4096_v(float4 p [[attribute(0)]], constant TintBlock &block [[buffer(1)]]) {
    return {p, block.tint};
}
'''

for name, text in [('flat.ll',flat),('color.ll',color),('inst.ll',inst),
                   ('sb4.ll',sb4),('sb16.ll',sb16),('sb4096.ll',sb4096),
                   ('state.metal',metal)]:
    # newline='' keeps the shipped LF endings on every platform: a
    # Windows run otherwise rewrites every fixture with CRLF and the
    # regeneration diff drowns the real change (seen 2026-12-27).
    (out/name).write_text(text, newline='')
print('fixtures written')


CASES = [
 # name, category, varies, fixture, expected reference, refuse, notes
 ("scissor-inside","scissor","scissor rect = full target (0,0,64,48)","flat+color","sb_exp_scissor_inside",False,"control case: scissor must not clip anything"),
 ("scissor-partial","scissor","scissor rect (20,10,24,16)","flat+color","sb_exp_scissor_partial",False,"red only inside the rect"),
 ("scissor-excluding","scissor","scissor rect (0,0,16,16) vs triangle in bottom-right","flat+color","sb_exp_scissor_excluding",False,"empty intersection: target stays at the clear colour"),
 ("viewport-full","viewport","viewport (0,0,64,48)","flat+color","sb_exp_viewport_full",False,"control case"),
 ("viewport-subrect","viewport","viewport (16,12,32,24)","flat+color","sb_exp_viewport_subrect",False,"Metal clips rasterization to the viewport rectangle"),
 ("viewport-offset","viewport","viewport (8,4,48,40)","flat+color","sb_exp_viewport_offset",False,"offset origin, smaller than the target"),
 ("index-u16","index","MTLIndexTypeUInt16, offset 0","flat+color","sb_exp_index_quads",False,"two quads: left green, right yellow"),
 ("index-u32","index","MTLIndexTypeUInt32, offset 0","flat+color","sb_exp_index_quads",False,"same geometry and expectation as index-u16"),
 ("index-offset-midbuffer","index","indexBufferOffset=12 bytes (u16) skipping a full-screen magenta quad","flat+color","sb_exp_index_quads",False,"if the offset were ignored the right half would be magenta"),
 ("base-vertex","base-vertex","drawIndexed baseVertex=4 over a 2-quad vertex buffer","flat+color","sb_exp_base_vertex",False,"fetches only the left green quad; right half stays cleared"),
 ("instancing-count1","instancing","instanceCount=1, instanced colour attribute","inst+color","sb_exp_instancing_count1",False,"only the first 16-pixel strip is drawn"),
 ("instancing-count4-divergent","instancing","instanceCount=4, per-instance colours R,G,Y,W, shader shifts x by 0.5*instance_id","inst+color","sb_exp_instancing_count4",False,"four 16-pixel strips"),
 ("setbytes-4","setbytes","setVertexBytes length 4 (uint packed RGBA 0xFFFF00FF)","sb4+color","sb_exp_setbytes_4",False,"smallest setBytes size"),
 ("setbytes-16","setbytes","setVertexBytes length 16 (float4 0.25,0.5,0.75,1.0)","sb16+color","sb_exp_setbytes_16",False,"mid size; expected bytes 64,128,191,255 within the harness tolerance of 1"),
 ("setbytes-4096","setbytes","setVertexBytes length 4096 (TintBlock: float4 tint then padding)","sb4096+color","sb_exp_setbytes_4096",False,"the documented 4 KB maximum"),
 ("setbytes-over-max-refused","setbytes","setVertexBytes length 8192","sb4096+color","refusal: length exceeds the documented 4096-byte setBytes limit",True,"expect a clean refusal and no draw"),
 ("blit-buffer-full","blit","copyFromBuffer offset 0 to offset 0, 256 bytes",None,"sb_ref_blit_buffer_full",False,"destination equals the source pattern"),
 ("blit-buffer-src-offset","blit","copyFromBuffer sourceOffset=16, size 64",None,"sb_ref_blit_buffer_src_offset",False,"rest of the destination keeps its 0xAA prefill"),
 ("blit-buffer-dst-offset","blit","copyFromBuffer destinationOffset=32, size 64",None,"sb_ref_blit_buffer_dst_offset",False,"bytes before and after the copied range keep 0xAA"),
 ("blit-texture-subrect","blit","copyFromTexture origin (4,4) size 8x8 to origin (2,3), 16x16 RGBA8",None,"sb_ref_blit_texture_subrect",False,"texels outside the destination rect keep the 9,9,9,255 prefill"),
 ("blit-buffer-to-texture-padded","blit","copyFromBuffer sourceBytesPerRow=40 into an 8x4 RGBA8 texture",None,"sb_ref_blit_buffer_to_texture",False,"8 padding bytes per row (0xEE) must be skipped, not sampled"),
 ("blit-oversize-refused","blit","copyFromBuffer size 512 from a 256-byte source",None,"refusal: copy size exceeds the source buffer length",True,"expect a clean refusal and an unchanged destination"),
]
with open(out/'manifest-state-blit.jsonl','w', newline='') as f:
    for name,cat,varies,fixture,expected,refuse,notes in CASES:
        f.write(json.dumps({"name":name,"category":cat,"varies":varies,
            "fixture":fixture,"metal_source":"state.metal" if fixture else None,
            "expected":expected,"expected_source":"reference_state_blit.h",
            "driver_should_refuse":refuse,"notes":notes})+"\n")
print('manifest written:', len(CASES), 'cases')
