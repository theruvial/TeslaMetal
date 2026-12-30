source_filename = "scene.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!44}
!air.language_version = !{!45}
!44 = !{i32 2, i32 8, i32 0}
!45 = !{!"Metal", i32 4, i32 0, i32 0}
!air.kernel = !{!0}
!0 = !{ptr @paint_k, !1, !2}
!1 = !{}
!2 = !{!3}
!3 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<float, write>", !"air.arg_name", !"dest"}
declare void @air.write_texture_2d.v4f32(ptr addrspace(1), <2 x i32>, <4 x float>, i32, i32)
define void @paint_k(ptr addrspace(1) %dest) {
  call void @air.write_texture_2d.v4f32(ptr addrspace(1) %dest, <2 x i32> zeroinitializer, <4 x float> <float 1.0, float 0.0, float 0.0, float 1.0>, i32 0, i32 2)
  ret void
}
