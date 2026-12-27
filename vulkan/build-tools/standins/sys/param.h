/* STAND-IN for Darwin <sys/param.h>. */
#ifndef _WB_SYS_PARAM_H_
#define _WB_SYS_PARAM_H_
#include <sys/types.h>
#include <limits.h>
#define MAXPATHLEN 1024
#define MAXCOMLEN 16
#ifndef MIN
#define MIN(a,b) (((a)<(b))?(a):(b))
#endif
#ifndef MAX
#define MAX(a,b) (((a)>(b))?(a):(b))
#endif
#define howmany(x, y) (((x) + ((y) - 1)) / (y))
#define roundup(x, y) ((((x)+((y)-1))/(y))*(y))
#define powerof2(x) ((((x)-1)&(x))==0)
#endif
