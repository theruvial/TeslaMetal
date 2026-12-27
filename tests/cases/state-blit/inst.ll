source_filename = "state.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!44}
!air.language_version = !{!45}
!44 = !{i32 2, i32 8, i32 0}
!45 = !{!"Metal", i32 4, i32 0, i32 0}
!air.vertex = !{!0}
!0 = !{ptr @inst_v, !1, !4}
!1 = !{!2, !3}
!2 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}
!3 = !{!"air.vertex_output", !"user(tint)", !"air.arg_type_name", !"float4", !"air.arg_name", !"tint"}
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
  %o0 = insertvalue <{ <4 x float>, <4 x float> }> undef, <4 x float> %np, 0
  %o1 = insertvalue <{ <4 x float>, <4 x float> }> %o0, <4 x float> %itint, 1
  ret <{ <4 x float>, <4 x float> }> %o1
}
