/* Offline declarations only */
typedef unsigned mach_msg_type_number_t;
typedef unsigned long vm_size_t;
typedef int *host_info64_t;
typedef struct { unsigned free_count,inactive_count; } vm_statistics64_data_t;
enum { KERN_SUCCESS=0, HOST_VM_INFO, HOST_VM_INFO64_COUNT };
unsigned mach_host_self(void);
int host_statistics64(unsigned,int,host_info64_t,unsigned *);
int host_page_size(unsigned,vm_size_t *);
#define PAGE_SIZE 4096
