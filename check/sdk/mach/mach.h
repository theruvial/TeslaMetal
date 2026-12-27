#include <stdint.h>
typedef struct { uint64_t resident_size; } mach_task_basic_info_data_t;
typedef unsigned mach_msg_type_number_t;
typedef int *task_info_t;
enum { MACH_TASK_BASIC_INFO_COUNT, MACH_TASK_BASIC_INFO, KERN_SUCCESS=0 };
unsigned mach_task_self(void);
int task_info(unsigned,int,task_info_t,mach_msg_type_number_t *);
