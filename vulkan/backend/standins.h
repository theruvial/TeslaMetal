/* Declarations only for the SDK-free Monterey syntax pass. */
#define EINVAL 1
#define ENOENT 2
#define ENODEV 3
#define ENOTSUP 4
#define EIO 5
#define ENOSPC 6
#define EBADF 7
#define EEXIST 8
#define EPROTO 9
#define EBUSY 10
#define ETIMEDOUT 11
#define EACCES 12
#define ENOMEM 13
#define E2BIG 14
#define EAGAIN 15
extern void *stderr;
int fprintf(void *, const char *, ...);
int snprintf(char *, size_t, const char *, ...);
int strcmp(const char *, const char *);
void *memcpy(void *, const void *, size_t);
void *calloc(size_t, size_t);
void free(void *);
