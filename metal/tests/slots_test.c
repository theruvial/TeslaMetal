// SPDX-License-Identifier: MIT
#undef NDEBUG
#include <assert.h>
#include <string.h>
#include "../Imports.h"
static TVSlot s[TVSlots];
static uint64_t tick;
static int made;
static char ids[64];
static int fetch(int picture,size_t bytes,int most){
    int at=tvSlotFind(s,&ids[picture]);
    if(at>=0){s[at].used=++tick;return 1;}
    for(;;){
        int act=tvSlotRoom(s,bytes,1,most,&at);
        assert(act!=TVSlotNone);
        if(act==TVSlotFree)break;
        assert(!s[at].busy);
        s[at]=(TVSlot){0};
    }
    s[at]=(TVSlot){.owner=&ids[picture],.bytes=bytes,.used=++tick,.kept=1};
    made++;
    return 0;
}
static void clear(void){memset(s,0,sizeof s);made=0;}
static void test_a_ring_of_27_video_pictures_is_registered_once(void){
    clear();
    for(int i=0;i<2700;i++)fetch(i%27,1384448,TVSlots);
    assert(made==27);
}
static void test_an_older_kernel_gets_no_more_than_eight(void){
    clear();
    for(int i=0;i<270;i++)fetch(i%27,1384448,TVSlotsSafe);
    int n=0;
    for(int i=0;i<TVSlots;i++)n+=s[i].owner!=NULL;
    assert(n==TVSlotsSafe);
}
static void test_kept_pictures_leave_slots_and_bytes_for_the_desktop(void){
    clear();
    for(int i=0;i<60;i++)fetch(i,4096,TVSlots);
    int n=0,at;
    for(int i=0;i<TVSlots;i++)n+=s[i].owner!=NULL;
    assert(n==TVKeptSlots);
    clear();
    for(int i=0;i<20;i++)fetch(i,(size_t)8<<20,TVSlots);
    size_t sum=0;
    for(int i=0;i<TVSlots;i++)sum+=s[i].bytes;
    assert(sum==TV_KEPT_BYTES);
    assert(tvSlotRoom(s,(size_t)4<<20,0,TVSlots,&at)==TVSlotFree);
}
static void test_a_busy_one_is_never_let_go(void){
    clear();
    int at;
    for(int i=0;i<TVSlotsSafe;i++)s[i]=(TVSlot){.owner=&ids[i],.bytes=4096,.busy=1,.kept=1};
    assert(tvSlotRoom(s,4096,0,TVSlotsSafe,&at)==TVSlotNone);
    assert(tvSlotStale(s,1e9)<0);
    s[3].busy=0;
    assert(tvSlotRoom(s,4096,0,TVSlotsSafe,&at)==TVSlotDrop&&at==3);
    for(int i=0;i<TVSlots;i++)s[i]=(TVSlot){.owner=&ids[i],.bytes=(size_t)8<<20,.busy=i<8};
    assert(tvSlotRoom(s,4096,0,TVSlots,&at)==TVSlotNone); // 64 MiB are busy
}
static void test_only_kept_ones_go_stale(void){
    clear();
    s[0]=(TVSlot){.owner=&ids[0],.when=1};
    s[1]=(TVSlot){.owner=&ids[1],.when=1,.kept=1};
    assert(tvSlotStale(s,1+TV_KEPT_SECONDS-.1)<0);
    assert(tvSlotStale(s,1+TV_KEPT_SECONDS)==1);
}
static void test_only_whole_pages_up_to_8_mib_are_kept(void){
    assert(tvKeptSpan(8192,1384448)==1384448);
    assert(!tvKeptSpan(8200,4096)&&!tvKeptSpan(8192,5000)&&!tvKeptSpan(0,4096)&&!tvKeptSpan(8192,0));
    assert(!tvKeptSpan(8192,((size_t)8<<20)+4096));
}
static void test_without_keeping_no_more_than_eight_old_pictures_stay_wired(void){
    const size_t sizes[]={1384448,(size_t)6<<20};
    for(int k=0;k<2;k++){
        clear();
        for(int i=0;i<40;i++){ // each video picture arrives as a new texture, so none is ever found again
            int at;
            while(tvSlotRoom(s,sizes[k],0,tvSlotMost(0),&at)==TVSlotDrop)s[at]=(TVSlot){0};
            s[at]=(TVSlot){.owner=&ids[i],.bytes=sizes[k],.used=++tick};
        }
        size_t sum=0;
        int n=0;
        for(int i=0;i<TVSlots;i++){n+=s[i].owner!=NULL;sum+=s[i].bytes;}
        assert(n<=TVSlotsSafe&&sum<=TV_IMPORT_BYTES/2);
    }
    assert(tvSlotMost(1)==TVSlots);
}
int main(void){
    test_without_keeping_no_more_than_eight_old_pictures_stay_wired();
    test_a_ring_of_27_video_pictures_is_registered_once();
    test_an_older_kernel_gets_no_more_than_eight();
    test_kept_pictures_leave_slots_and_bytes_for_the_desktop();
    test_a_busy_one_is_never_let_go();
    test_only_kept_ones_go_stale();
    test_only_whole_pages_up_to_8_mib_are_kept();
}
