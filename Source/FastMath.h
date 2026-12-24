#pragma once
// The knee and the transformer's tanh without the maths library: several values at once, with
// polynomials accurate to about 1e-13 (Tools/FastMathTest.cpp checks this). Plain Clang/GCC vectors, so
// Apple Silicon and Intel run the same code. Needs IEEE rules: don't build with fast-math.
#include <cmath>
#include <cstdint>
#include <cstring>

namespace lustre::fast
{
// Two doubles: one register on Apple Silicon and on Intel
typedef double  V __attribute__ ((vector_size (16)));
typedef int64_t I __attribute__ ((vector_size (16)));
#define LUSTRE_INLINE inline __attribute__ ((always_inline))

LUSTRE_INLINE void splat (V& v, double x) noexcept { v = V { x, x }; }

// v <- log2 (v), for normal positive values
LUSTRE_INLINE void log2 (V& v) noexcept
{
    constexpr int64_t kSqrtHalf = 0x3fe6a09e667f3bcd, kOne = 0x3ff0000000000000;
    constexpr double kMagic = 6755399441055744.0;   // 1.5 * 2^52: integer <-> double by addition
    const I bits = (I) v + (kOne - kSqrtHalf);
    const V e = (V) (((bits >> 52) - 1023) + (int64_t) 0x4338000000000000) - kMagic;
    const V m = (V) ((bits & 0x000fffffffffffff) + kSqrtHalf);          // sqrt(1/2) .. sqrt(2)
    const V s = (m - 1.0) / (m + 1.0), z = s * s, z2 = z * z, z4 = z2 * z2;
    // 2 / ln 2 * atanh (s)
    constexpr double c = 2.8853900817779268;
    const V p = (c + z * (c / 3)) + z2 * (c / 5 + z * (c / 7)) + z4 * ((c / 9 + z * (c / 11)) + z2 * (c / 13 + z * (c / 15)));
    v = e + s * p;
}

// v <- 2^v, clamped to 2^-1000 .. 2^1000
LUSTRE_INLINE void exp2 (V& v) noexcept
{
    constexpr double kMagic = 6755399441055744.0;
    V lo, hi; splat (lo, -1000.0); splat (hi, 1000.0);
    v = v > lo ? v : lo;
    v = v < hi ? v : hi;
    const V t = v + kMagic;
    const V x = (v - (t - kMagic)) * 0.69314718055994530942, x2 = x * x, x4 = x2 * x2;   // -0.35 .. 0.35
    const V p = (1.0 + x) + x2 * (1.0 / 2 + x * (1.0 / 6))
              + x4 * ((1.0 / 24 + x * (1.0 / 120)) + x2 * (1.0 / 720 + x * (1.0 / 5040)))
              + x4 * x4 * ((1.0 / 40320 + x * (1.0 / 362880)) + x2 * (1.0 / 3628800));
    v = p * (V) (((I) t + 1023) << 52);
}

// q = 1 + |z|^n and r = q^(-1/n), so knee (z) = z * r and its slope = r / q
LUSTRE_INLINE void knee (const V& z, double n, double invN, V& q, V& r) noexcept
{
    V a = (V) ((I) z & 0x7fffffffffffffff), tiny;
    splat (tiny, 1.0e-300);
    a = a > tiny ? a : tiny;
    log2 (a);
    a = a * n;
    exp2 (a);
    q = 1.0 + a;
    r = q;
    log2 (r);
    r = r * -invN;
    exp2 (r);
}

LUSTRE_INLINE void knee (double z, double n, double invN, double& q, double& r) noexcept
{
    V v, qq, rr;
    splat (v, z);
    knee (v, n, invN, qq, rr);
    q = qq[0]; r = rr[0];
}

// tanh: a continued fraction for the usual small flux, the library for the rest
inline double tanh (double x) noexcept
{
    const double z = x * x;
    if (! (z < 1.0)) return std::tanh (x);
    return x * (34459425.0 + z * (4729725.0 + z * (135135.0 + z * (990.0 + z))))
             / (34459425.0 + z * (16216200.0 + z * (945945.0 + z * (13860.0 + z * 45.0))));
}
} // namespace lustre::fast
