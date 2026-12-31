#ifndef TVK_CONTROL_H
#define TVK_CONTROL_H
#include "tvk_abi.h"
#define TVK_OP_STATUS 10u
#define TVK_OP_CYCLE 11u
/* Level 3, root only. No user-supplied address or register value. */
#define TVK_OP_FULL 15u
/* Divider field of the forced core slowdown: 2 = divide by 4 as the firmware leaves it, 1 = by 2, 0 = none. */
enum { TVK_FULL_NONE, TVK_FULL_HALF, TVK_FULL_BACK, TVK_FULL_STATE };
struct tvk_full_req { struct tvk_hdr h; uint32_t action, reserved; };
struct tvk_full_reply { uint32_t field, tripped, seconds, degrees; };
TVK_SIZE(tvk_full_req, 24);
TVK_SIZE(tvk_full_reply, 16);
/* tvk_hdr only. CYCLE has no reply. STATUS returns this structure. */
struct gpu_status {
 uint32_t level,boot0,up,lost,reason,active,bound,put;
 uint64_t submitted,completed;
 uint32_t reg[32],value[32];
};
/* Request the larger STATUS output to obtain completed batches. A 1.0.0
 * reader still gets exactly the original prefix. Counts are service-wide. */
struct gpu_transfers {
 uint64_t scanned_bytes,upload_bytes,upload_ns,merge_bytes,merge_ns;
};
struct gpu_status_ext {
 struct gpu_status base;
 uint64_t batches;
 struct gpu_transfers last,total;
};
/* 1.3.0 clock STATUS. No input register selector. Previous STATUS sizes
 * are unchanged and never read clock registers. */
struct gpu_status_clocks {
 struct gpu_status_ext ext;
 uint32_t reg[17], value[17];
};
/* 1.3.25 thermal STATUS, read only (2026-12-30). The arithmetic rate is 2/5 of what the PLLs say, and the thermal
 * block (envytools rnndb/pm/ptherm.xml) can divide the graphics clock without the PLL registers showing it. */
#define TVK_HEAT_REGS 16
struct gpu_status_heat {
 struct gpu_status_ext ext;
 uint32_t reg[TVK_HEAT_REGS], value[TVK_HEAT_REGS];
};
#endif
