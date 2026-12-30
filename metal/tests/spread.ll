source_filename = "scene.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!44}
!air.language_version = !{!45}
!44 = !{i32 2, i32 8, i32 0}
!45 = !{!"Metal", i32 4, i32 0, i32 0}
!air.kernel = !{!0, !5}
!0 = !{ptr @spread_k, !1, !2}
!5 = !{ptr @pair_k, !1, !2}
!1 = !{}
!2 = !{!3, !4}
!3 = !{i32 0, !"air.texture", !"air.location_index", i32 0, i32 1, !"air.write", !"air.arg_type_name", !"texture2d<float, write>", !"air.arg_name", !"dest"}
!4 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"gid"}
declare void @air.write_texture_2d.v4f32(ptr addrspace(1), <2 x i32>, <4 x float>, i32, i32)
declare float @air.convert.f.f32.u.i32(i32)
define void @spread_k(ptr addrspace(1) %dest, <2 x i32> %gid) {
  %x = extractelement <2 x i32> %gid, i32 0
  %y = extractelement <2 x i32> %gid, i32 1
  %fx = call float @air.convert.f.f32.u.i32(i32 %x)
  %fy = call float @air.convert.f.f32.u.i32(i32 %y)
  %a = insertelement <4 x float> <float 0.0, float 0.0, float 0.0, float 1.0>, float %fx, i32 0
  %b = insertelement <4 x float> %a, float %fy, i32 1
  call void @air.write_texture_2d.v4f32(ptr addrspace(1) %dest, <2 x i32> %gid, <4 x float> %b, i32 0, i32 2)
  ret void
}
define void @pair_k(ptr addrspace(1) %dest, <2 x i32> %gid) {
  %h = extractelement <2 x i32> %gid, i32 0
  %y = extractelement <2 x i32> %gid, i32 1
  %x = shl i32 %h, 1
  %x1 = or i32 %x, 1
  %fx = call float @air.convert.f.f32.u.i32(i32 %x)
  %fx1 = call float @air.convert.f.f32.u.i32(i32 %x1)
  %fy = call float @air.convert.f.f32.u.i32(i32 %y)
  %a = insertelement <4 x float> <float 0.0, float 0.0, float 0.0, float 1.0>, float %fx, i32 0
  %b = insertelement <4 x float> %a, float %fy, i32 1
  %b1 = insertelement <4 x float> %b, float %fx1, i32 0
  %at = insertelement <2 x i32> %gid, i32 %x, i32 0
  %at1 = insertelement <2 x i32> %gid, i32 %x1, i32 0
  call void @air.write_texture_2d.v4f32(ptr addrspace(1) %dest, <2 x i32> %at, <4 x float> %b, i32 0, i32 2)
  call void @air.write_texture_2d.v4f32(ptr addrspace(1) %dest, <2 x i32> %at1, <4 x float> %b1, i32 0, i32 2)
  ret void
}
