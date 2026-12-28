/*
 * NVAF clock decoding from Linux 6.12 nouveau nvkm/subdev/clk/gt215.c.
 * Copyright 2012 Red Hat Inc.
 * Authors: Ben Skeggs, Roy Spliet
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 *
 * Operate only on captured values. Unroll the read_clk/read_pll recursion
 * at the NVAF reference PLLs, whose input is always 0x471c in MHz.
 */
#ifndef TVK_CLOCKS_H
#define TVK_CLOCKS_H
#include "tvk_control.h"

static uint32_t clock_word(const struct gpu_status_clocks *s,uint32_t reg)
{
    for (unsigned i=0;i<17;i++) if (s->reg[i]==reg) return s->value[i];
    return UINT32_MAX;
}

static int valid_clocks(const struct gpu_status_clocks *s)
{
    if (s->ext.base.boot0!=0x0af000a2 || s->ext.base.lost) return 0;
    for (unsigned i=0;i<3;i++) {
        uint32_t pll=i==2 ? 0x4000 : 0x4200+32*i;
        if (clock_word(s,pll)==UINT32_MAX || clock_word(s,pll+4)==UINT32_MAX ||
            clock_word(s,0x4120+4*i)==UINT32_MAX || clock_word(s,0x4160+4*i)==UINT32_MAX)
            return 0;
    }
    for (unsigned i=0;i<2;i++) {
        uint32_t pll=0xe820+0x80*i;
        if (clock_word(s,pll)==UINT32_MAX || clock_word(s,pll+4)==UINT32_MAX) return 0;
    }
    return clock_word(s,0x471c)!=UINT32_MAX;
}

static uint32_t scaled(uint32_t khz,uint32_t coefficient,int reference)
{
    uint32_t n=(coefficient>>8)&255, m=coefficient&255;
    uint32_t p=reference ? 1 : (coefficient>>16)&63;
    return m && p ? khz*n/(m*p) : 0;
}

static uint32_t vco_khz(const struct gpu_status_clocks *s,uint32_t selector,uint32_t crystal)
{
    if (!selector) return crystal;
    if (selector==1) return 0;
    uint32_t pll=selector==2 ? 0xe820 : 0xe8a0;
    uint32_t control=clock_word(s,pll), ref=clock_word(s,0x471c)*1000;
    if (control&8) return ref;
    return control&1 ? scaled(ref,clock_word(s,pll+4),1) : 0;
}

static uint32_t mux_khz(const struct gpu_status_clocks *s,uint32_t ctl,uint32_t crystal)
{
    if (!(ctl&0x100)) return 0;
    if (ctl&0x400) return 108000;
    switch ((ctl>>12)&3) {
        case 0: return ctl&0x200 ? 0 : crystal;
        case 2: return ctl&0x40 ? 108000 : 100000;
        case 3:
            if (ctl&1)
                return vco_khz(s,(ctl>>4)&3,crystal)*2/(((ctl>>16)&63)+2);
    }
    return 0;
}

/* Domains 0,1,2 are core, shader, memory. Bypass bit wins over enable. */
static uint32_t clock_khz(const struct gpu_status_clocks *s,unsigned domain,uint32_t crystal)
{
    uint32_t pll=domain==2 ? 0x4000 : 0x4200+32*domain;
    uint32_t ctrl=clock_word(s,pll);
    if (ctrl&8) return mux_khz(s,clock_word(s,0x4160+4*domain),crystal);
    if (!(ctrl&1)) return 0;
    uint32_t input=mux_khz(s,clock_word(s,0x4120+4*domain),crystal);
    return scaled(input,clock_word(s,pll+4),0);
}
#endif
