// SPDX-License-Identifier: MIT
// Matching Metal source for vfmt_h_4.ll (hand-written AIR, assembled with llvm-as).
#include <metal_stdlib>
using namespace metal;
struct Out { float4 pos [[position]]; float4 tint [[user(tint)]]; };
vertex Out vfmt_v(float4 p [[attribute(0)]], half4 a [[attribute(1)]]) {
    Out o; o.pos = p; o.tint = float4(a); return o;
}
