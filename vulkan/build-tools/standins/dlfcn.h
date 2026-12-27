/* STAND-IN for Darwin <dlfcn.h>. */
#ifndef _WB_DLFCN_H_
#define _WB_DLFCN_H_
#define RTLD_LAZY 1
#define RTLD_NOW 2
#define RTLD_LOCAL 4
#define RTLD_GLOBAL 8
#define RTLD_FIRST 0x100
#define RTLD_DEFAULT ((void *)-2)
void *dlopen(const char *, int);
void *dlsym(void *, const char *);
int dlclose(void *);
char *dlerror(void);
typedef struct { const char *dli_fname; void *dli_fbase; } Dl_info;
int dladdr(const void *, void *);
#endif
