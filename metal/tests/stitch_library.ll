; Visible functions for the stitching tests, written by hand to match this Metal:
;   [[stitchable]] uint st_add(uint a, uint b) { return a + b; }
;   [[stitchable]] uint st_sub(uint a, uint b) { return a - b; }
;   [[stitchable]] void st_store(device uint* p, uint v) { *p = v; }
;   [[stitchable]] void st_double(device uint* p) { *p *= 2; }
;   [[stitchable]] uint st_load(device uint* p) { return *p; }
source_filename = "stitch_library.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!90}
!air.language_version = !{!91}
!90 = !{i32 2, i32 8, i32 0}
!91 = !{!"Metal", i32 4, i32 0, i32 0}
!air.visible = !{!0, !1, !2, !3, !4}
!0 = !{ptr @st_add, !10, !20}
!1 = !{ptr @st_sub, !10, !20}
!2 = !{ptr @st_store, !{}, !30}
!3 = !{ptr @st_double, !{}, !40}
!4 = !{ptr @st_load, !10, !40}
!10 = !{!11}
!11 = !{!"air.visible_output", !"air.arg_type_name", !"uint"}
!20 = !{!21, !22}
!21 = !{i32 0, !"air.visible_input", !"air.arg_type_name", !"uint", !"air.arg_name", !"a"}
!22 = !{i32 1, !"air.visible_input", !"air.arg_type_name", !"uint", !"air.arg_name", !"b"}
!30 = !{!31, !32}
!31 = !{i32 0, !"air.visible_input", !"air.arg_type_name", !"uint", !"air.arg_name", !"p"}
!32 = !{i32 1, !"air.visible_input", !"air.arg_type_name", !"uint", !"air.arg_name", !"v"}
!40 = !{!31}
define i32 @st_add(i32 %a, i32 %b) {
  %r = add i32 %a, %b
  ret i32 %r
}
define i32 @st_sub(i32 %a, i32 %b) {
  %r = sub i32 %a, %b
  ret i32 %r
}
define void @st_store(ptr addrspace(1) %p, i32 %v) {
  store i32 %v, ptr addrspace(1) %p, align 4
  ret void
}
define void @st_double(ptr addrspace(1) %p) {
  %v = load i32, ptr addrspace(1) %p, align 4
  %r = mul i32 %v, 2
  store i32 %r, ptr addrspace(1) %p, align 4
  ret void
}
define i32 @st_load(ptr addrspace(1) %p) {
  %v = load i32, ptr addrspace(1) %p, align 4
  ret i32 %v
}
