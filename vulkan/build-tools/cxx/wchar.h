/* Offline libc++ declarations. No wide character calls are implemented. */
#pragma once
#include <stddef.h>
typedef int mbstate_t;
typedef int wint_t;
extern "C" {
wchar_t *wcschr(const wchar_t *, wchar_t);
wchar_t *wcsrchr(const wchar_t *, wchar_t);
wchar_t *wcspbrk(const wchar_t *, const wchar_t *);
wchar_t *wcsstr(const wchar_t *, const wchar_t *);
wchar_t *wmemchr(const wchar_t *, wchar_t, size_t);
}
