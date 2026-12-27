#include <stddef.h>
#define CTL_HW 6
#define HW_MEMSIZE 24
int sysctl(int *,unsigned int,void *,size_t *,void *,size_t);
int sysctlbyname(const char *,void *,size_t *,void *,size_t);
