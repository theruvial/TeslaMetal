/* STAND-IN for Darwin <sys/types.h> (no macOS SDK on this machine).
 * Declares the documented Darwin type surface the sources use. */
#ifndef _WB_SYS_TYPES_H_
#define _WB_SYS_TYPES_H_
#include <stddef.h>
#include <stdint.h>
typedef int64_t  off_t;
typedef int      pid_t;
typedef unsigned int uid_t;
typedef unsigned int gid_t;
typedef unsigned int mode_t;
typedef unsigned int dev_t;
typedef uint64_t ino_t;
typedef long     nlink_t;
typedef long     time_t;
typedef long     clock_t;
typedef long     suseconds_t;
typedef unsigned int useconds_t;
typedef int64_t  blkcnt_t;
typedef int      blksize_t;
typedef uint32_t fsblkcnt_t;
typedef uint32_t fsfilcnt_t;
typedef int      key_t;
typedef unsigned int id_t;
typedef char *   caddr_t;
typedef unsigned char  u_char;
typedef unsigned short u_short;
typedef unsigned int   u_int;
typedef unsigned long  u_long;
typedef int64_t  quad_t;
typedef uint64_t u_quad_t;
typedef int32_t  daddr_t;
typedef uint32_t fixpt_t;
#ifndef _SIZE_T_DEFINED
#endif
typedef long ssize_t;
/* Darwin declares the pthread opaque types here (sys/_types/_pthread_types.h). */
struct _opaque_pthread_t;
typedef struct _opaque_pthread_t *pthread_t;
typedef struct { long __sig; char __opaque[56]; } pthread_mutex_t;
typedef struct { long __sig; char __opaque[40]; } pthread_cond_t;
typedef struct { long __sig; char __opaque[64]; } pthread_attr_t;
typedef struct { long __sig; char __opaque[16]; } pthread_mutexattr_t;
typedef struct { long __sig; char __opaque[8]; }  pthread_condattr_t;
typedef struct { long __sig; char __opaque[8]; }  pthread_once_t;
typedef unsigned long pthread_key_t;
typedef struct { long __sig; char __opaque[192]; } pthread_rwlock_t;
typedef struct { long __sig; char __opaque[16]; } pthread_rwlockattr_t;
#endif
