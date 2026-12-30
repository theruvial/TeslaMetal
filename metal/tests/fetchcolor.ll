source_filename = "fetchcolor.metal"
target triple = "air64_v28-apple-macosx26.0.0"
!air.version = !{!44}
!air.language_version = !{!45}
!44 = !{i32 2, i32 8, i32 0}
!45 = !{!"Metal", i32 4, i32 0, i32 0}
!air.fragment = !{!0}
!0 = !{ptr @fetchcolor_f, !1, !3}
!1 = !{!2}
!2 = !{!"air.render_target", i32 0, i32 0, !"air.arg_type_name", !"float4"}
!3 = !{!4}
!4 = !{i32 0, !"air.render_target", i32 0, !"air.arg_type_name", !"float4", !"air.arg_name", !"fb"}
define <4 x float> @fetchcolor_f(<4 x float> %fb) {
  %dim = fmul <4 x float> %fb, <float 5.000000e-01, float 5.000000e-01, float 5.000000e-01, float 1.000000e+00>
  ret <4 x float> %dim
}
