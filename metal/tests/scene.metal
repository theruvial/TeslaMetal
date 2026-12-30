// SPDX-License-Identifier: MIT
// Source equivalents for the hand-written AIR fixtures.
#include <metal_stdlib>
using namespace metal;
struct In { float4 p [[attribute(0)]]; float4 c [[attribute(1)]]; };
struct Out { float4 pos [[position]]; float4 tint [[user(tint)]]; };
vertex Out flat_v(In v [[stage_in]]) { return {v.p, v.c}; }
vertex Out cube_v(In v [[stage_in]], constant float4x4 &m [[buffer(1)]]) {
    return {m * v.p, v.c};
}
fragment float4 color_f(Out v [[stage_in]]) { return v.tint; }
fragment float4 texture_f(Out v [[stage_in]], texture2d<float> tex [[texture(0)]],
                          sampler s [[sampler(0)]]) {
    return tex.sample(s, v.tint.xy);
}
kernel void fill_k(device uint *out [[buffer(0)]], uint gid [[thread_position_in_grid]]) {
    out[gid] = gid + 13;
}
kernel void paint_k(texture2d<float,access::write> dest [[texture(0)]]) {
    dest.write(float4(1,0,0,1),uint2(0));
}
kernel void fetch_k(device float4 *out [[buffer(0)]],texture2d<float> tex [[texture(0)]],
                    sampler s [[sampler(0)]],constant float4 &bias [[buffer(1)]]) {
    *out = tex.sample(s,float2(0.5),level(0)) + bias;
}
