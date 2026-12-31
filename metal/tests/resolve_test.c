// What a pass does with a multisample attachment when it ends: a wrong answer loses the picture.
#include <assert.h>
#include <stdio.h>
#include "../Resolve.h"

static TVEnd ask(unsigned action,bool target,unsigned samples){
    TVEnd e={0};
    e.ok=tvEnd(action,target,samples,&e.store,&e.resolve);
    return e;
}
static void plain_passes_are_unchanged(void){
    TVEnd e=ask(1,false,1);assert(e.ok&&e.store&&!e.resolve);
    e=ask(0,false,1);assert(e.ok&&!e.store&&!e.resolve);
    e=ask(4,false,1);assert(e.ok&&e.store&&!e.resolve);
}
static void resolving_keeps_the_samples_only_when_asked(void){
    TVEnd e=ask(2,true,4);assert(e.ok&&!e.store&&e.resolve);
    e=ask(3,true,4);assert(e.ok&&e.store&&e.resolve);
}
static void an_undecided_action_does_both(void){
    TVEnd e=ask(4,true,4);assert(e.ok&&e.store&&e.resolve);
}
static void store_and_discard_leave_the_target_alone(void){
    TVEnd e=ask(1,true,4);assert(e.ok&&e.store&&!e.resolve);
    e=ask(0,true,4);assert(e.ok&&!e.store&&!e.resolve);
}
static void impossible_requests_are_refused(void){
    assert(!ask(2,false,4).ok);  // nowhere to resolve to
    assert(!ask(1,true,1).ok);   // a target on a single sample attachment
    assert(!ask(2,false,1).ok);
    assert(!ask(5,false,4).ok);  // custom sample positions
}
int main(void){
    plain_passes_are_unchanged();
    resolving_keeps_the_samples_only_when_asked();
    an_undecided_action_does_both();
    store_and_discard_leave_the_target_alone();
    impossible_requests_are_refused();
    puts("Multisample store actions passed.");
    return 0;
}
