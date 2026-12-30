; fragment float4 link_f(float4 tint [[user(tint)]]) { return tvk_tint(tint); }
source_filename = "linked_fragment.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!90}
!air.language_version = !{!91}
!90 = !{i32 2, i32 8, i32 0}
!91 = !{!"Metal", i32 4, i32 0, i32 0}
!air.fragment = !{!0}
!air.visible_function_references = !{!20}
!20 = !{!"air.visible_function_reference", ptr @__ref, !"tvk_tint"}
!0 = !{ptr @link_f, !1, !3}
!1 = !{!2}
!2 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!3 = !{!4}
!4 = !{i32 0, !"air.fragment_input", !"user(tint)", !"air.center", !"air.perspective", !"air.arg_type_name", !"float4", !"air.arg_name", !"tint"}
declare <4 x float> @__ref(<4 x float>)
define <4 x float> @link_f(<4 x float> %tint) {
  %r = call <4 x float> @__ref(<4 x float> %tint)
  ret <4 x float> %r
}
