source_filename = "scene.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!44}
!air.language_version = !{!45}
!44 = !{i32 2, i32 8, i32 0}
!45 = !{!"Metal", i32 4, i32 0, i32 0}
!air.kernel = !{!0}
!0 = !{ptr @fetch_k, !1, !2}
!1 = !{}
!2 = !{!3, !4, !5, !6}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"out"}
!4 = !{i32 1, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.sample", !"air.arg_type_name", !"texture2d<float, sample>", !"air.arg_name", !"tex"}
!5 = !{i32 2, !"air.sampler", !"air.location_index", i32 0, i32 1, !"air.arg_type_name", !"sampler", !"air.arg_name", !"s"}
!6 = !{i32 3, !"air.buffer", !"air.buffer_size", i32 16, !"air.location_index", i32 1, i32 1, !"air.read", !"air.address_space", i32 2, !"air.arg_type_size", i32 16, !"air.arg_type_align_size", i32 16, !"air.arg_type_name", !"float4", !"air.arg_name", !"bias"}
define void @fetch_k(ptr addrspace(1) %out, ptr addrspace(1) %tex, ptr addrspace(2) %s, ptr addrspace(2) readonly %bias) {
  %value = call { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1) %tex, ptr addrspace(2) %s, <2 x float> <float 0.5, float 0.5>, i1 true, <2 x i32> zeroinitializer, i1 true, float 0.0, float 0.0, i32 0)
  %rgba = extractvalue { <4 x float>, i8 } %value, 0
  %v = load <4 x float>, ptr addrspace(2) %bias, align 16
  %sum = fadd <4 x float> %v, %rgba
  store <4 x float> %sum, ptr addrspace(1) %out, align 16
  ret void
}
declare { <4 x float>, i8 } @air.sample_texture_2d.v4f32(ptr addrspace(1), ptr addrspace(2), <2 x float>, i1, <2 x i32>, i1, float, float, i32)
