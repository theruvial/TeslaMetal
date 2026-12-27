// SPDX-License-Identifier: MIT
// Matching Metal source for vfmt_u16_4.ll (hand-written AIR, assembled with llvm-as).
#include <metal_stdlib>
using namespace metal;
struct Out { float4 pos [[position]]; float4 tint [[user(tint)]]; };
vertex Out vfmt_v(float4 p [[attribute(0)]], ushort4 a [[attribute(1)]]) {
    Out o; o.pos = p; o.tint = float4((float(a.x))/255.0,(float(a.y))/255.0,(float(a.z))/255.0,(float(a.w))/255.0); return o;
}
