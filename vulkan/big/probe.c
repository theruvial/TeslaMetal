/* The guard for TVK_PRESENT=quad as its own command, to run before anything
 * that uses the path. Off screen: no window. Run as root from vulkan/:
 *   TVK_PRESENT is set by the program itself; built by build-on-mac.sh live.
 * SPDX-License-Identifier: MIT */
static void fail(const char *op,int code,int line);
#include "../vulkan-tests/setup.h"
static void fail(const char *op,int code,int line)
{
    printf("{\"error\":\"%s\",\"code\":%d,\"line\":%d}\n",op,code,line);
    exit(1);
}
#include "present.inc"

/* `tvk-present-probe direct` also checks drawing into imported memory (tvkimport=1). */
int main(int argc,char **argv)
{
    const int direct=argc==2 && !strcmp(argv[1],"direct");
    setvbuf(stdout,NULL,_IOLBF,0);
    REQUIRE(!setenv("TVK_PRESENT",direct?"direct":"quad",1),"environment");
    start(); COPY(FROM_DEVICE) CLEAR(FROM_DEVICE)
    VK(CreateCommandPool,dev,&(VkCommandPoolCreateInfo){
        .sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO},NULL,&pool);
    present_load();
    /* Small and awkward first: odd width, so rows have padding to guard. */
    static const struct { unsigned w,h,rounds; } sizes[]={
        {331,197,8},{640,480,4},{1280,800,4}};
    for (unsigned i=0;i<sizeof sizes/sizeof sizes[0];i++) {
        const char *bad=present_probe_size(sizes[i].w,sizes[i].h,sizes[i].rounds,0);
        if (!bad && direct) bad=present_probe_size(sizes[i].w,sizes[i].h,sizes[i].rounds,1);
        printf("{\"probe\":\"%ux%u\",\"rounds\":%u,\"result\":\"%s\"}\n",
               sizes[i].w,sizes[i].h,sizes[i].rounds,bad?bad:"pass");
        if (bad) return 1;
    }
    printf("{\"probe\":\"%s present\",\"result\":\"pass\"}\n",direct?"direct":"quad");
    return 0;
}
