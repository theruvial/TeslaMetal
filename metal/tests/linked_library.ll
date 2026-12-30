; Visible functions for the linking tests, written by hand to match this Metal:
;   [[visible]] uint tvk_offset(uint x) { return x + 7; }
;   [[visible]] uint tvk_scale(uint x)  { return x * 3 + tvk_offset(x); }
;   constant uint factor [[function_constant(0)]];
;   [[visible]] uint tvk_times(uint x)  { return x * factor; }
;   [[visible]] float4 tvk_tint(float4 c) { return c * 0.5; }
source_filename = "linked_library.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!90}
!air.language_version = !{!91}
!90 = !{i32 2, i32 8, i32 0}
!91 = !{!"Metal", i32 4, i32 0, i32 0}
@factor = local_unnamed_addr addrspace(2) externally_initialized constant i32 undef, section "air.fc_initializer", align 4
!air.function_constants = !{!30}
!30 = !{ptr addrspace(2) @factor, !"uint", !"factor", i32 0}
!air.visible = !{!0, !1, !2, !3}
!air.visible_function_references = !{!20}
!20 = !{!"air.visible_function_reference", ptr @__tvk_offset_ref, !"tvk_offset"}
!0 = !{ptr @tvk_offset, !4, !6}
!1 = !{ptr @tvk_scale, !4, !6}
!2 = !{ptr @tvk_times, !4, !6}
!3 = !{ptr @tvk_tint, !8, !10}
!4 = !{!5}
!5 = !{!"air.visible_output", !"air.arg_type_name", !"uint"}
!6 = !{!7}
!7 = !{i32 0, !"air.visible_input", !"air.arg_type_name", !"uint", !"air.arg_name", !"x"}
!8 = !{!9}
!9 = !{!"air.visible_output", !"air.arg_type_name", !"float4"}
!10 = !{!11}
!11 = !{i32 0, !"air.visible_input", !"air.arg_type_name", !"float4", !"air.arg_name", !"c"}
declare i32 @__tvk_offset_ref(i32)
define i32 @tvk_offset(i32 %x) {
  %r = add i32 %x, 7
  ret i32 %r
}
define i32 @tvk_scale(i32 %x) {
  %a = mul i32 %x, 3
  %b = call i32 @__tvk_offset_ref(i32 %x)
  %r = add i32 %a, %b
  ret i32 %r
}
define i32 @tvk_times(i32 %x) {
  %f = load i32, ptr addrspace(2) @factor, align 4
  %r = mul i32 %x, %f
  ret i32 %r
}
define <4 x float> @tvk_tint(<4 x float> %c) {
  %r = fmul <4 x float> %c, <float 0.5, float 0.5, float 0.5, float 0.5>
  ret <4 x float> %r
}
