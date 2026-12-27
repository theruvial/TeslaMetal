/* SPDX-License-Identifier: MIT
 * Challenge the ray oracle independently with the app's indexed geometry,
 * forward transform, triangle edge functions and Z-buffering. */
#include "reference.h"
#include "../../vulkan/live/cube.h"
#include <assert.h>
#include <stdio.h>

struct projected { double x,y,z; };
static double edge(struct projected a,struct projected b,struct projected p)
{
    return (p.x-a.x)*(b.y-a.y)-(p.y-a.y)*(b.x-a.x);
}

static void rasterize(uint8_t *bytes,int use_depth)
{
    float m[16];
    struct scene scene;
    geometry(&scene);
    camera(m,WIDTH,HEIGHT,0);
    struct projected points[24];
    for (int i=0;i<24;i++) {
        double out[4]={0};
        for (int j=0;j<4;j++) for (int k=0;k<4;k++)
            out[j]+=m[4*k+j]*scene.vertices[i].p[k];
        assert(out[3]==1);
        points[i]=(struct projected){WIDTH*(1+out[0])/2,HEIGHT*(1-out[1])/2,out[2]};
    }
    for (int y=0;y<HEIGHT;y++) for (int x=0;x<WIDTH;x++) {
        uint8_t *dst=bytes+4*(WIDTH*y+x);
        memcpy(dst,(uint8_t[]){0,0,255,255},4);
        struct projected p={x+.5,y+.5,0};
        double z=1;
        for (int i=0;i<36;i+=3) {
            struct projected a=points[scene.indices[i]];
            struct projected b=points[scene.indices[i+1]];
            struct projected c=points[scene.indices[i+2]];
            double area=edge(a,b,c);
            double alpha=edge(b,c,p)/area, beta=edge(c,a,p)/area, gamma=edge(a,b,p)/area;
            if (alpha<0 || beta<0 || gamma<0) continue;
            double depth=a.z*alpha+b.z*beta+c.z*gamma;
            if (use_depth && depth>=z) continue;
            z=depth;
            for (int j=0;j<4;j++)
                dst[j]=(uint8_t)round(255*scene.vertices[scene.indices[i]].color[j]);
        }
    }
}

int main(void)
{
    uint8_t bytes[WIDTH*HEIGHT*4];
    rasterize(bytes,1);
    assert(verify(CUBE,bytes));
    rasterize(bytes,0);
    assert(!verify(CUBE,bytes));
    for (enum probe k=CLEAR;k<=BLEND;k++) {
        for (int y=0;y<HEIGHT;y++) for (int x=0;x<WIDTH;x++)
            expected(k,x,y,bytes+4*(y*WIDTH+x));
        assert(verify(k,bytes));
        for (int i=0;i<4;i++) {
            bytes[i]^=255;
            assert(!verify(k,bytes));
            bytes[i]^=255;
        }
    }
    return 0;
}
