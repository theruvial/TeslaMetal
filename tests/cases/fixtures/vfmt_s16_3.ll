source_filename = "vfmt_s16_3.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!44}
!air.language_version = !{!45}
!44 = !{i32 2, i32 8, i32 0}
!45 = !{!"Metal", i32 4, i32 0, i32 0}
!air.vertex = !{!0}
!0 = !{ptr @vfmt_v, !1, !4}
!1 = !{!2, !3}
!2 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}
!3 = !{!"air.vertex_output", !"user(tint)", !"air.arg_type_name", !"float4", !"air.arg_name", !"tint"}
!4 = !{!5, !6}
!5 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"p"}
!6 = !{i32 1, !"air.vertex_input", !"air.location_index", i32 1, i32 1, !"air.arg_type_name", !"short3", !"air.arg_name", !"a"}
define <{ <4 x float>, <4 x float> }> @vfmt_v(<4 x float> %p, <3 x i16> %a) {
  %w = sitofp <3 x i16> %a to <3 x float>
  %x = fadd <3 x float> %w, <float 128.0, float 128.0, float 128.0>
  %v = fdiv <3 x float> %x, <float 255.0, float 255.0, float 255.0>
  %e0 = extractelement <3 x float> %v, i32 0
  %e1 = extractelement <3 x float> %v, i32 1
  %e2 = extractelement <3 x float> %v, i32 2
  %t0 = insertelement <4 x float> <float 0.0, float 0.0, float 0.0, float 1.0>, float %e0, i32 0
  %t1 = insertelement <4 x float> %t0, float %e1, i32 1
  %t2 = insertelement <4 x float> %t1, float %e2, i32 2
  %o0 = insertvalue <{ <4 x float>, <4 x float> }> undef, <4 x float> %p, 0
  %o1 = insertvalue <{ <4 x float>, <4 x float> }> %o0, <4 x float> %t2, 1
  ret <{ <4 x float>, <4 x float> }> %o1
}
