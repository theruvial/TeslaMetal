source_filename = "fault.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!10}
!air.language_version = !{!11}
!10 = !{i32 2, i32 8, i32 0}
!11 = !{!"Metal", i32 4, i32 0, i32 0}
!air.kernel = !{!0, !5, !6}
!0 = !{ptr @good_k, !1, !2}
!5 = !{ptr @write_k, !1, !2}
!6 = !{ptr @read_k, !1, !2}
!1 = !{}
!2 = !{!3}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 4, !"air.arg_type_align_size", i32 4, !"air.arg_type_name", !"uint", !"air.arg_name", !"out"}
define void @good_k(ptr addrspace(1) %out) {
  store i32 13, ptr addrspace(1) %out, align 4
  ret void
}
; 3 GiB past the buffer: far above the 512 MiB the driver ever maps, so it can only fault.
define void @write_k(ptr addrspace(1) %out) {
  %p = getelementptr i32, ptr addrspace(1) %out, i64 805306368
  store i32 13, ptr addrspace(1) %p, align 4
  ret void
}
define void @read_k(ptr addrspace(1) %out) {
  %p = getelementptr i32, ptr addrspace(1) %out, i64 805306368
  %v = load i32, ptr addrspace(1) %p, align 4
  store i32 %v, ptr addrspace(1) %out, align 4
  ret void
}
