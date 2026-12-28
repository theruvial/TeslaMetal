#ifndef TVK_CONTROL_H
#define TVK_CONTROL_H
#include "tvk_abi.h"
#define TVK_OP_STATUS 10u
#define TVK_OP_CYCLE 11u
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
#endif
