/* STAND-IN for Darwin <math.h>. */
#ifndef _WB_MATH_H_
#define _WB_MATH_H_
#define HUGE_VAL (__builtin_huge_val())
#define HUGE_VALF (__builtin_huge_valf())
#define HUGE_VALL (__builtin_huge_vall())
#define INFINITY (__builtin_inff())
#define NAN (__builtin_nanf(""))
#define FP_INFINITE 1
#define FP_NAN 2
#define FP_NORMAL 4
#define FP_SUBNORMAL 8
#define FP_ZERO 16
#define fpclassify(x) __builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, FP_SUBNORMAL, FP_ZERO, x)
#define isfinite(x) __builtin_isfinite(x)
#define isinf(x) __builtin_isinf(x)
#define isnan(x) __builtin_isnan(x)
#define isnormal(x) __builtin_isnormal(x)
#define signbit(x) __builtin_signbit(x)
#define M_E 2.7182818284590452354
#define M_LOG2E 1.4426950408889634074
#define M_LOG10E 0.43429448190325182765
#define M_LN2 0.69314718055994530942
#define M_LN10 2.30258509299404568402
#define M_PI 3.14159265358979323846
#define M_PI_2 1.57079632679489661923
#define M_PI_4 0.78539816339744830962
#define M_1_PI 0.31830988618379067154
#define M_2_PI 0.63661977236758134308
#define M_2_SQRTPI 1.12837916709551257390
#define M_SQRT2 1.41421356237309504880
#define M_SQRT1_2 0.70710678118654752440
double fabs(double);
float fabsf(float);
long double fabsl(long double);
double floor(double);
double ceil(double);
double round(double);
double trunc(double);
double rint(double);
double nearbyint(double);
long lrint(double);
long long llrint(double);
long lround(double);
long long llround(double);
double sqrt(double);
double pow(double, double);
double exp(double);
double exp2(double);
double expm1(double);
double log(double);
double log2(double);
double log10(double);
double log1p(double);
double sin(double);
double cos(double);
double tan(double);
double asin(double);
double acos(double);
double atan(double);
double atan2(double, double);
double sinh(double);
double cosh(double);
double tanh(double);
double fmod(double, double);
double remainder(double, double);
double fmin(double, double);
double fmax(double, double);
double fdim(double, double);
double copysign(double, double);
float copysignf(float, float);
double hypot(double, double);
double scalbn(double, int);
double ldexp(double, int);
double frexp(double, int *);
double modf(double, double *);
int ilogb(double);

/* C99 float and long-double variants (documented <math.h> surface). */
float fabsf(float);
float floorf(float);
float ceilf(float);
float roundf(float);
float truncf(float);
float rintf(float);
float nearbyintf(float);
long lrintf(float);
long long llrintf(float);
long lroundf(float);
long long llroundf(float);
float sqrtf(float);
float powf(float, float);
float expf(float);
float exp2f(float);
float expm1f(float);
float logf(float);
float log2f(float);
float log10f(float);
float log1pf(float);
float sinf(float);
float cosf(float);
float tanf(float);
float asinf(float);
float acosf(float);
float atanf(float);
float atan2f(float, float);
float sinhf(float);
float coshf(float);
float tanhf(float);
float fmodf(float, float);
float remainderf(float, float);
float fminf(float, float);
float fmaxf(float, float);
float fdimf(float, float);
float hypotf(float, float);
float scalbnf(float, int);
float ldexpf(float, int);
float frexpf(float, int *);
float modff(float, float *);
long double floorl(long double);
long double ceill(long double);
long double roundl(long double);
long double truncl(long double);
long double rintl(long double);
long lrintl(long double);
long long llrintl(long double);
long double sqrtl(long double);
long double powl(long double, long double);
long double expl(long double);
long double logl(long double);
long double log2l(long double);
long double log10l(long double);
long double fmodl(long double, long double);
long double fminl(long double, long double);
long double fmaxl(long double, long double);
long double copysignl(long double, long double);
double fma(double,double,double);
float fmaf(float,float,float);
double nextafter(double, double);
float nextafterf(float, float);

#endif
