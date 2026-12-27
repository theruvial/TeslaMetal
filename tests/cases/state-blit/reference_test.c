/* SPDX-License-Identifier: MIT
 * Offline cross-check for reference_state_blit.h. A small independent
 * edge-function rasterizer (the pattern of metal/tests/oracle_test.c)
 * replays each render case from raw geometry + encoder state and must
 * agree with the analytic references on every pixel. Blit references
 * are probed against hand-computed byte values. No Metal, no driver.
 */
#include "reference_state_blit.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct tri { double x[3], y[3]; const uint8_t *col; }; /* NDC positions */
struct vp { double ox, oy, w, h; };
struct rect { int x, y, w, h; };

static double edge(double ax, double ay, double bx, double by, double px, double py)
{ return (px-ax)*(by-ay) - (py-ay)*(bx-ax); }

static void raster(const struct tri *tris, int n, struct vp v, struct rect sc,
                   uint8_t out[SB_H][SB_W][4])
{
    for (int y=0;y<SB_H;y++) for (int x=0;x<SB_W;x++) {
        uint8_t *dst = out[y][x];
        memcpy(dst, SB_CLEAR, 4);
        if (!(x>=sc.x && x<sc.x+sc.w && y>=sc.y && y<sc.y+sc.h)) continue;
        double cx = x+.5, cy = y+.5;
        if (!(cx>=v.ox && cx<v.ox+v.w && cy>=v.oy && cy<v.oy+v.h)) continue; /* Metal clips to the viewport */
        for (int t=0;t<n;t++) {
            double sx[3], sy[3];
            for (int i=0;i<3;i++) {
                sx[i] = v.ox + (tris[t].x[i]+1)/2 * v.w;
                sy[i] = v.oy + (1 - (tris[t].y[i]+1)/2) * v.h;
            }
            double a = edge(sx[1],sy[1],sx[2],sy[2],cx,cy);
            double b = edge(sx[2],sy[2],sx[0],sy[0],cx,cy);
            double c = edge(sx[0],sy[0],sx[1],sy[1],cx,cy);
            if ((a>=0 && b>=0 && c>=0) || (a<=0 && b<=0 && c<=0))
                memcpy(dst, tris[t].col, 4);
        }
    }
}

static void check(const char *name, const struct tri *tris, int n, struct vp v,
                  struct rect sc, void (*exp)(int,int,uint8_t[4]))
{
    static uint8_t out[SB_H][SB_W][4];
    raster(tris, n, v, sc, out);
    for (int y=0;y<SB_H;y++) for (int x=0;x<SB_W;x++) {
        uint8_t want[4]; exp(x, y, want);
        if (memcmp(out[y][x], want, 4)) {
            fprintf(stderr, "%s: pixel %d,%d got %u,%u,%u want %u,%u,%u\n",
                    name, x, y, out[y][x][0], out[y][x][1], out[y][x][2],
                    want[0], want[1], want[2]);
            assert(0);
        }
    }
    printf("ok %s\n", name);
}

#define T3(ax,ay,bx,by,cx,cy,col) {{ax,bx,cx},{ay,by,cy},col}
static const struct vp FULLVP = {0,0,SB_W,SB_H};
static const struct rect FULLSC = {0,0,SB_W,SB_H};

int main(void)
{
    /* Big triangle covering the whole viewport, red. */
    const struct tri big_red[] = { T3(-1,-1, 3,-1, -1,3, SB_RED) };
    check("scissor-inside", big_red, 1, FULLVP, FULLSC, sb_exp_scissor_inside);
    check("scissor-partial", big_red, 1, FULLVP, (struct rect){20,10,24,16}, sb_exp_scissor_partial);
    const struct tri small_br[] = { T3(0.25,-1, 1,-1, 1,-0.25, SB_RED) };
    check("scissor-excluding", small_br, 1, FULLVP, (struct rect){0,0,16,16}, sb_exp_scissor_excluding);
    check("viewport-full", big_red, 1, FULLVP, FULLSC, sb_exp_viewport_full);
    check("viewport-subrect", big_red, 1, (struct vp){16,12,32,24}, FULLSC, sb_exp_viewport_subrect);
    check("viewport-offset", big_red, 1, (struct vp){8,4,48,40}, FULLSC, sb_exp_viewport_offset);

    /* Quads: A left green, B right yellow, M full magenta (each 2 tris). */
    const struct tri quadA[] = { T3(-1,-1, 0,-1, -1,1, SB_GREEN), T3(0,-1, 0,1, -1,1, SB_GREEN) };
    const struct tri quadB[] = { T3(0,-1, 1,-1, 0,1, SB_YELLOW), T3(1,-1, 1,1, 0,1, SB_YELLOW) };
    const struct tri quadM[] = { T3(-1,-1, 1,-1, -1,1, SB_MAGENTA), T3(1,-1, 1,1, -1,1, SB_MAGENTA) };
    struct tri ab[4]; memcpy(ab, quadA, sizeof quadA); memcpy(ab+2, quadB, sizeof quadB);
    check("index-u16", ab, 4, FULLVP, FULLSC, sb_exp_index_quads);
    check("index-u32", ab, 4, FULLVP, FULLSC, sb_exp_index_quads);
    /* Wrong behaviour (offset ignored) must NOT match the offset case:
     * magenta+A would leave the right half magenta, not yellow. */
    struct tri mab[6]; memcpy(mab, quadM, sizeof quadM); memcpy(mab+2, quadA, sizeof quadA);
    {
        static uint8_t out[SB_H][SB_W][4];
        raster(mab, 4, FULLVP, FULLSC, out); /* first 12 indices worth: M + A */
        assert(!memcmp(out[24][40], SB_MAGENTA, 4));
    }
    check("index-offset-midbuffer", ab, 4, FULLVP, FULLSC, sb_exp_index_quads);
    check("base-vertex", quadA, 2, FULLVP, FULLSC, sb_exp_base_vertex);

    /* Instancing: base quad x in [-1,-0.5], shifted 0.5 per instance. */
    {
        static const uint8_t (*cols[4])[4] = {&SB_RED,&SB_GREEN,&SB_YELLOW,&SB_WHITE};
        struct tri inst[8]; int n=0;
        for (int i=0;i<4;i++) {
            double x0 = -1 + 0.5*i, x1 = x0 + 0.5;
            inst[n++] = (struct tri){{x0,x1,x0},{-1,-1,1},*cols[i]};
            inst[n++] = (struct tri){{x1,x1,x0},{-1,1,1},*cols[i]};
        }
        check("instancing-count1", inst, 2, FULLVP, FULLSC, sb_exp_instancing_count1);
        check("instancing-count4", inst, 8, FULLVP, FULLSC, sb_exp_instancing_count4);
    }

    /* setBytes tints on the big triangle. */
    const struct tri big_mag[] = { T3(-1,-1, 3,-1, -1,3, SB_MAGENTA) };
    static const uint8_t SB16COL[4] = {64,128,191,255};
    const struct tri big_sb16[] = { T3(-1,-1, 3,-1, -1,3, SB16COL) };
    const struct tri big_cyan[] = { T3(-1,-1, 3,-1, -1,3, SB_CYAN) };
    check("setbytes-4", big_mag, 1, FULLVP, FULLSC, sb_exp_setbytes_4);
    check("setbytes-16", big_sb16, 1, FULLVP, FULLSC, sb_exp_setbytes_16);
    check("setbytes-4096", big_cyan, 1, FULLVP, FULLSC, sb_exp_setbytes_4096);

    /* Blit references probed against hand-computed values. */
    {
        uint8_t d[256];
        sb_ref_blit_buffer_full(d);
        assert(d[0]==3 && d[1]==10 && d[255]==(uint8_t)(255*7+3));
        sb_ref_blit_buffer_src_offset(d);
        assert(d[0]==(uint8_t)(16*7+3) && d[63]==(uint8_t)(79*7+3) && d[64]==0xAA);
        sb_ref_blit_buffer_dst_offset(d);
        assert(d[31]==0xAA && d[32]==3 && d[95]==(uint8_t)(63*7+3) && d[96]==0xAA);
        uint8_t t[16*16*4];
        sb_ref_blit_texture_subrect(t);
        assert(!memcmp(t+4*(3*16+2), (uint8_t[]){64,64,128,255}, 4));   /* dst(2,3)=src(4,4) */
        assert(!memcmp(t+4*(10*16+9), (uint8_t[]){176,176,128,255}, 4)); /* dst(9,10)=src(11,11) */
        assert(!memcmp(t+4*(0*16+0), (uint8_t[]){9,9,9,255}, 4));        /* untouched corner */
        assert(!memcmp(t+4*(11*16+2), (uint8_t[]){9,9,9,255}, 4));       /* just below the rect */
        uint8_t img[8*4*4];
        sb_ref_blit_buffer_to_texture(img);
        assert(!memcmp(img+4*(1*8+3), (uint8_t[]){96,64,77,255}, 4));
        assert(!memcmp(img+4*(3*8+7), (uint8_t[]){224,192,77,255}, 4));
        printf("ok blit references\n");
    }
    printf("state-blit references: all cross-checks passed\n");
    return 0;
}
