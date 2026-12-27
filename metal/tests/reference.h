/* SPDX-License-Identifier: MIT
 * Independent expected images. No vertex data, indices, camera matrix or
 * renderer state enter the oracle. Coordinates are Metal pixel centers. */
#include <math.h>
#include <stdint.h>
enum probe { DEVICE, COPY, CLEAR, TRIANGLE, CUBE, TEXTURE, BLEND };
enum { WIDTH=64, HEIGHT=48 };

/* A ray parallel to the view Z axis intersects three pairs of planes.
 * Use the nearest slab entrance to pick the visible face directly. */
static int cube_face(double x, double y)
{
    double c=cos(.65), s=sin(.65), u=cos(.46), v=sin(.46);
    double origin[]={c*x+s*v*y, u*y, s*x-c*v*y};
    double ray[]={-s*u,v,c*u};
    double first=-100, second=-100, last=100;
    int face=-1;
    for (int i=0;i<3;i++) {
        double front=(ray[i]<0 ? 1 : -1);
        double a=(front-origin[i])/ray[i], b=(-front-origin[i])/ray[i];
        if (a>first) {
            second=first;
            first=a;
            face=2*i+(front>0);
        } else if (a>second) second=a;
        if (b<last) last=b;
    }
    /* Ignore ties at silhouettes and at creases. One raster subpixel
     * at this scale can change which triangle owns a sample. */
    if (fabs(first-last)<.005 || first-second<.005) return -2;
    return first<last ? face : -1;
}

static int expected(enum probe k,int x,int y,uint8_t rgba[4])
{
    rgba[0]=0; rgba[1]=0; rgba[2]=255; rgba[3]=255;
    if (k==CLEAR) return 1;
    if (k==CUBE) {
        static const uint8_t faces[][3]={
            {20,166,255},{15,92,217},{89,255,224},{255,110,48},{255,61,107},{153,71,255}
        };
        int f=cube_face((x+.5-WIDTH/2)*4/HEIGHT,(HEIGHT/2-y-.5)*4/HEIGHT);
        if (f==-2) return 0;
        if (f>=0) for (int j=0;j<3;j++) rgba[j]=faces[f][j];
        return 1;
    }
    double u=(x+.5-WIDTH/8)/(WIDTH*.75), v=(y+.5-HEIGHT/8)/(HEIGHT*.75);
    if (u<0 || v<0 || u+v>1) return 1;
    if (k==BLEND) { rgba[0]=128; rgba[2]=127; }
    else if (k==TEXTURE) {
        rgba[0]=u<.5 ? 255 : 0;
        rgba[1]=v<.5 ? 255 : 0;
        rgba[2]=0;
    } else {
        rgba[0]=(uint8_t)(255*u+.5);
        rgba[1]=(uint8_t)(255*v+.5);
        rgba[2]=(uint8_t)(255*(1-u-v)+.5);
    }
    return 1;
}

static int verify(enum probe k,const uint8_t *pixels)
{
    unsigned count=0;
    for (int y=0;y<HEIGHT;y++) for (int x=0;x<WIDTH;x++) {
        uint8_t target[4];
        if (!expected(k,x,y,target)) continue;
        count++;
        for (int i=0;i<4;i++) {
            int diff=(int)pixels[(y*WIDTH+x)*4+i]-target[i];
            if (diff < -1 || diff > 1) return 0;
        }
    }
    return count>WIDTH*HEIGHT*99/100;
}
