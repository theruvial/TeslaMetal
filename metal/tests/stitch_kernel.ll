; kernel void stitch_k(device uint* out, uint gid [[thread_position_in_grid]]) { tvk_stitched(&out[gid], gid); }
; tvk_stitched is made by function stitching.
source_filename = "stitch_k.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!90}
!air.language_version = !{!91}
!90 = !{i32 2, i32 8, i32 0}
!91 = !{!"Metal", i32 4, i32 0, i32 0}
!air.kernel = !{!0}
!air.visible_function_references = !{!20}
!20 = !{!"air.visible_function_reference", ptr @__ref, !"tvk_stitched"}
!0 = !{ptr @stitch_k, !1, !2}
!1 = !{}
!2 = !{!3, !4}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
!4 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint", !"air.arg_name", !"gid"}
declare void @__ref(ptr addrspace(1), i32)
define void @stitch_k(ptr addrspace(1) %out, i32 %gid) {
  %idx = zext i32 %gid to i64
  %p = getelementptr i32, ptr addrspace(1) %out, i64 %idx
  call void @__ref(ptr addrspace(1) %p, i32 %gid)
  ret void
}
