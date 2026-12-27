/* STAND-IN for Darwin <execinfo.h>. */
#ifndef _WB_EXECINFO_H_
#define _WB_EXECINFO_H_
#include <stddef.h>
int backtrace(void **, int);
char **backtrace_symbols(void *const *, int);
void backtrace_symbols_fd(void *const *, int, int);
#endif
