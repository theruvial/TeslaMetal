/* SPDX-License-Identifier: MIT
 * Build check, no GPU: the translator library loads on this machine and turns
 * the test pipelines' AIR into SPIR-V. Run from the source root. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tvk_m2v.h"

static TVKLib *load(const char *name)
{
    static unsigned char data[1<<20];
    char path[128], error[1024]={0};
    snprintf(path,sizeof path,"metal/tests/%s.air",name);
    FILE *file=fopen(path,"rb");
    size_t n=file ? fread(data,1,sizeof data,file) : 0;
    if (file) fclose(file);
    TVKLib *lib=n ? tvk_m2v_open(data,n,error) : NULL;
    if (!lib) fprintf(stderr,"%s: %s\n",path,n ? error : "cannot read");
    return lib;
}

static int render(const char *vertex,const char *fragment,int depth)
{
    TVKRender r={.color=70,.depth=depth ? 252 : 0};
    r.attributes[0]=(TVKAttr){31,0,0};
    r.attributes[1]=(TVKAttr){31,16,0};
    r.layouts[0]=(TVKLayout){32,1,1};
    TVKLib *v=load(vertex), *f=load(fragment);
    char error[1024]={0};
    TVKPipe *p=v && f ? tvk_m2v_render(v,0,f,0,&r,error) : NULL;
    int ok=p && tvk_m2v_output(p)->vertex.bytes && tvk_m2v_output(p)->fragment.bytes;
    printf("{\"translate\":\"%s+%s\",\"pass\":%s}\n",vertex,fragment,ok ? "true" : "false");
    if (!ok) fprintf(stderr,"%s\n",error);
    tvk_m2v_free(p);
    tvk_m2v_close(v);
    tvk_m2v_close(f);
    return ok;
}

int main(void)
{
    if (tvk_m2v_abi()!=1) return 1;
    return render("flat","color",0) && render("cube","color",1) && render("flat","texture",0) ? 0 : 1;
}
