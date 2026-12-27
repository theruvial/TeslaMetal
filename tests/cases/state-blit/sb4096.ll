source_filename = "state.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!44}
!air.language_version = !{!45}
!44 = !{i32 2, i32 8, i32 0}
!45 = !{!"Metal", i32 4, i32 0, i32 0}
!air.vertex = !{!0}
!0 = !{ptr @sb4096_v, !1, !4}
!1 = !{!2, !3}
!2 = !{!"air.position", !"air.arg_type_name", !"float4", !"air.arg_name", !"pos"}
!3 = !{!"air.vertex_output", !"user(tint)", !"air.arg_type_name", !"float4", !"air.arg_name", !"tint"}
!4 = !{!5, !6}
!5 = !{i32 0, !"air.vertex_input", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"float4", !"air.arg_name", !"p"}
!6 = !{i32 1, !"air.buffer", !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.struct_type_info", !7, !"air.arg_type_size", i32 4096, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"TintBlock", !"air.arg_name", !"block"}
!7 = !{i32 0, i32 16, i32 0, !"float4", !"tint", i32 16, i32 1, i32 4080, !"uchar", !"pad"}
define <{ <4 x float>, <4 x float> }> @sb4096_v(<4 x float> %p, ptr addrspace(2) %block) {
  %t = load <4 x float>, ptr addrspace(2) %block, align 16
  %o0 = insertvalue <{ <4 x float>, <4 x float> }> undef, <4 x float> %p, 0
  %o1 = insertvalue <{ <4 x float>, <4 x float> }> %o0, <4 x float> %t, 1
  ret <{ <4 x float>, <4 x float> }> %o1
}
