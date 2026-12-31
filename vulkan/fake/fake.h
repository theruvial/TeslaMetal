/* A second, test-only view of the machine. None of the device's allocator,
 * slot, VM, packet or completion helpers participate in the simulator. */
#ifndef TVK_FAKE_H
#define TVK_FAKE_H
#define tvk_channel tvk_kernel_channel
#include "tvk_hw.h"
#undef tvk_channel
#include "tvk_iokit.h"
#include "fake_sdk.h"
#include <assert.h>
enum { BASE=0x04000000, LIMIT=0x05000000, CLIENT=0x04100000,
       GET=0xc02088, PUT=0xc0208c, SLOT=0x2604, FAULT=0x100c90 };
enum injection { NONE, STALL, MISS, MMU, UNSAFE, CORRUPT, HANG_TLB, UNOWNED, READONLY, DOWN, BEFORE_SYS, AFTER_SYS, STALE_SYS };
struct chip {
 uint32_t regs[0x1000000/4], ram[(LIMIT-BASE)/4];
 uint32_t owner[(LIMIT-CLIENT)/4096], handle[(LIMIT-CLIENT)/4096];
 uint32_t sys[262144], wired, enabled;
 uint32_t inst,fc,sub[8],state[0x2000/4],gr_pc;
 uint32_t reset,bind,slots,uploads,writes,scheduled,decoded,denied,copies,draws,clears,kills;
 uint64_t ns;
 FILE *trace;
 enum injection inject;
 uint32_t record[8]; /* the page fault words behind 0x100c94 */
};
extern struct chip hw;
extern struct gpu dev;
#define R(a) hw.regs[(a)/4]
#define ARRAY_N(x) (sizeof(x)/sizeof((x)[0]))
static inline uint32_t *phys(uint32_t a) {
 assert(a>=BASE && a<LIMIT && !(a&3));
 return hw.ram+(a-BASE)/4;
}
static inline void trace(char tag, uint32_t a, uint32_t v) {
 if (hw.trace) fprintf(hw.trace,"%c %x %x\n",tag,a,v);
}
void execute(void);
void boot(unsigned level);
int fake_kill(tvk_dev_t port);
void expect_no_clients(void);
extern int fail_at,allocations,die_at,events;
#endif
