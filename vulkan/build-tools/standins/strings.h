/* STAND-IN for Darwin <strings.h>. */
#ifndef _WB_STRINGS_H_
#define _WB_STRINGS_H_
#include <stddef.h>
void bcopy(const void *, void *, size_t);
void bzero(void *, size_t);
int bcmp(const void *, const void *, size_t);
char *index(const char *, int);
char *rindex(const char *, int);
int ffs(int);
int strcasecmp(const char *, const char *);
int strncasecmp(const char *, const char *, size_t);
#endif
