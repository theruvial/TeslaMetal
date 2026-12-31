// SPDX-License-Identifier: MIT
// What the end of a pass does with one attachment (2026-12-31). The numbers are MTLStoreAction's:
// 0 discard, 1 store, 2 resolve, 3 store and resolve, 4 decided later (keep both, lose nothing).
#include <stdbool.h>
typedef struct { bool ok,store,resolve; } TVEnd;
static inline bool tvEnd(unsigned action,bool target,unsigned samples,bool *store,bool *resolve){
    *store=action==1||action==3||action==4;
    *resolve=target&&(action==2||action==3||action==4);
    if(action>4||(target&&samples<2))return false;
    return target||(action!=2&&action!=3);
}
