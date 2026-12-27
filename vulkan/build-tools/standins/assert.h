/* STAND-IN for Darwin <assert.h>. */
#ifndef _WB_ASSERT_H_
#define _WB_ASSERT_H_
#ifdef NDEBUG
#define assert(e) ((void)0)
#else
void __assert_rtn(const char *, const char *, int, const char *);
#ifndef static_assert
#define static_assert _Static_assert
#endif
#define assert(e) (((e) ? (void)0 : __assert_rtn(#e, __FILE__, __LINE__, __func__)), (void)0)
#endif
#endif
#ifndef __cplusplus
#ifndef static_assert
#define static_assert _Static_assert
#endif
#endif
