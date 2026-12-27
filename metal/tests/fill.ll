source_filename = "scene.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!44}
!air.language_version = !{!45}
!44 = !{i32 2, i32 8, i32 0}
!45 = !{!"Metal", i32 4, i32 0, i32 0}
!air.kernel = !{!0}
!0 = !{ptr @fill_k, !1, !2}
!1 = !{}
!2 = !{!3, !4}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
!4 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"gid"}
define void @fill_k(ptr addrspace(1) %out, i32 %gid) {
  %idx = zext i32 %gid to i64
  %p = getelementptr i32, ptr addrspace(1) %out, i64 %idx
  %value = add i32 %gid, 13
  store i32 %value, ptr addrspace(1) %p, align 4
  ret void
}
