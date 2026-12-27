/* STAND-IN for Darwin <mach/mach_time.h>. */
#ifndef _WB_MACH_TIME_H_
#define _WB_MACH_TIME_H_
#include <stdint.h>
typedef int kern_return_t;
struct mach_timebase_info { uint32_t numer; uint32_t denom; };
typedef struct mach_timebase_info mach_timebase_info_data_t;
typedef struct mach_timebase_info *mach_timebase_info_t;
kern_return_t mach_timebase_info(mach_timebase_info_t);
uint64_t mach_absolute_time(void);
uint64_t mach_continuous_time(void);
#endif
