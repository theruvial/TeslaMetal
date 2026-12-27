// SPDX-License-Identifier: MIT
// Matching Metal source for vfmt_h_2.ll (hand-written AIR, assembled with llvm-as).
#include <metal_stdlib>
using namespace metal;
struct Out { float4 pos [[position]]; float4 tint [[user(tint)]]; };
vertex Out vfmt_v(float4 p [[attribute(0)]], half2 a [[attribute(1)]]) {
    Out o; o.pos = p; o.tint = float4(float2(a), 0.0, 1.0); return o;
}
