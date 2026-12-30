// Round 9 proof shader (our own): a fragment function that reads the current
// colour of attachment 0 through framebuffer fetch and darkens it.
// The .ll beside it is the same function as hand-written AIR, in the style of
// the other metal/tests fixtures; the .air is assembled from the .ll with
// llvm-as, exactly like the nine fixtures check.py regenerates.
#include <metal_stdlib>
using namespace metal;

fragment float4 fetchcolor_f(float4 fb [[color(0)]])
{
    return float4(fb.rgb * 0.5f, fb.a);
}
