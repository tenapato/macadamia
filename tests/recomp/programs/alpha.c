// SPDX-License-Identifier: GPL-3.0-or-later
// Program "alpha": one executable, no modules. Instruction semantics and control flow inside one image.
#include "guest.h"
#include <immintrin.h>

static u64 rng = 0x9e3779b97f4a7c15ull;
static u64 next(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

NOINLINE static u64 integers(void) {
  u64 h = 1;
  for (int i = 0; i < 2000; ++i) {
    const u64 a = next(), b = next() | 1; const u32 s = a & 63;
    h = mix(h, a * b); h = mix(h, a / b); h = mix(h, a % (b >> 40 | 1));
    h = mix(h, (u64)((int64_t)a / (int64_t)(b >> 33 | 1))); h = mix(h, (u64)((int64_t)a >> s));
    h = mix(h, a << s | a >> (-s & 63)); h = mix(h, __builtin_popcountll(a)); h = mix(h, _tzcnt_u64(a)); h = mix(h, _lzcnt_u64(b));
    h = mix(h, _andn_u64(a, b)); h = mix(h, _bextr_u64(a, 5, 17)); h = mix(h, __builtin_bswap64(a));
    h = mix(h, (uint8_t)a * (uint8_t)b); h = mix(h, (uint16_t)((int16_t)a / (int16_t)(b | 1)));
    h = mix(h, (u64)((unsigned __int128)a * b >> 64));
  }
  return h;
}
NOINLINE static u64 carry(void) {   // add/adc and sub/sbb chains, div and idiv of a 128-bit dividend
  unsigned long long a[4] = {next(), next(), next(), next()}, b[4] = {next(), next(), next(), next()};
  u64 h = 2;
  for (int r = 0; r < 200; ++r) {
    unsigned char c = 0;
    for (int i = 0; i < 4; ++i) c = _addcarry_u64(c, a[i], b[i], &a[i]);
    h = mix(h, c); c = 0;
    for (int i = 0; i < 4; ++i) c = _subborrow_u64(c, b[i], a[3 - i], &b[i]);
    h = mix(h, c + a[0] + b[3]);
    u64 q, m; const u64 d = a[1] | 1ull << 63, hi = b[1] % d;
    __asm__("divq %4" : "=a"(q), "=d"(m) : "a"(b[0]), "d"(hi), "r"(d) : "cc");
    h = mix(mix(h, q), m);
    int64_t sq, sm; const int64_t n = (int64_t)a[2], sd = (int64_t)(b[2] >> 20 | 3);
    __asm__("cqto; idivq %3" : "=a"(sq), "=&d"(sm) : "a"(n), "r"(sd) : "cc");
    h = mix(mix(h, sq), sm);
  }
  return h;
}
NOINLINE static u64 switches(u64 n) {   // a dense switch: a jump table
  u64 h = 3;
  for (u64 i = 0; i < n; ++i) {
    const u64 x = next();
    switch (x % 13) {
      case 0: h += x; break;            case 1: h ^= x >> 3; break;        case 2: h = h * 31 + 7; break;
      case 3: h -= x << 5; break;       case 4: h = ~h; break;             case 5: h = mix(h, i); break;
      case 6: h ^= h << 9; /* fall through */
      case 7: h += 0x1234567; break;    case 8: h = h << 7 | h >> 57; break; case 9: h ^= x * x; break;
      case 10: h -= i; break;           case 11: h = mix(h, x); break;     default: h += 1; break;
    }
  }
  return h;
}
typedef u64 (*Op)(u64, u64);
NOINLINE static u64 op0(u64 a, u64 b) { return a + b * 3; }
NOINLINE static u64 op1(u64 a, u64 b) { return a ^ (b << 11); }
NOINLINE static u64 op2(u64 a, u64 b) { return mix(a, b); }
static const Op ops[4];
NOINLINE static u64 op3(u64 a, u64 b) { return b & 7 ? ops[b & 1](a, b >> 1) : a; }   // an indirect tail call
static const Op ops[4] = {op0, op1, op2, op3};
NOINLINE static u64 indirect(void) { u64 h = 4; for (int i = 0; i < 3000; ++i) { const u64 x = next(); h = ops[x & 3](h, x >> 2); } return h; }
NOINLINE static u64 ackermann(u64 m, u64 n) { return !m ? n + 1 : !n ? ackermann(m - 1, 1) : ackermann(m - 1, ackermann(m, n - 1)); }

static float fa[256] __attribute__((aligned(32))), fb[256] __attribute__((aligned(32)));
static double da[128] __attribute__((aligned(32)));
NOINLINE static u64 vectors(void) {
  for (int i = 0; i < 256; ++i) { fa[i] = (float)(int32_t)next() * 0x1p-20f; fb[i] = (float)(i - 100) * 0.37f; }
  for (int i = 0; i < 128; ++i) da[i] = (double)(int64_t)next() * 0x1p-40;
  u64 h = 5;
  __m256 sum = _mm256_setzero_ps();
  for (int i = 0; i < 256; i += 8) {
    const __m256 x = _mm256_load_ps(fa + i), y = _mm256_load_ps(fb + i);
    const __m256 z = _mm256_add_ps(_mm256_mul_ps(x, y), _mm256_div_ps(x, _mm256_add_ps(_mm256_mul_ps(y, y), _mm256_set1_ps(1))));
    const __m256 w = _mm256_blendv_ps(z, _mm256_sqrt_ps(_mm256_andnot_ps(_mm256_set1_ps(-0.0f), z)), _mm256_cmp_ps(x, y, _CMP_LT_OQ));
    const __m256 c = _mm256_permute2f128_ps(w, x, 0x21);   // across the two 128-bit halves
    sum = _mm256_add_ps(sum, _mm256_hadd_ps(c, _mm256_shuffle_ps(w, y, 0x4e)));
    _mm256_store_ps(fb + i, w);
    h = mix(h, _mm256_movemask_ps(w));
  }
  __m256d d = _mm256_set1_pd(1);
  for (int i = 0; i < 128; i += 4) d = _mm256_sub_pd(_mm256_max_pd(d, _mm256_load_pd(da + i)), _mm256_round_pd(_mm256_load_pd(da + i), 1));
  float s[8]; double e[4]; _mm256_storeu_ps(s, sum); _mm256_storeu_pd(e, d);
  for (int i = 0; i < 8; ++i) h = mix(h, bitsf(s[i]));
  for (int i = 0; i < 4; ++i) h = mix(h, bits(e[i]));
  // a VEX-coded 128-bit write clears the upper half of the register
  __m256i r = _mm256_set1_epi32(-1); 
  __asm__("vmovdqa %0, %%ymm0\n vpaddd %%xmm0, %%xmm0, %%xmm0\n vmovdqa %%ymm0, %0" : "+m"(r) : : "xmm0");
  u64 t[4]; _mm256_storeu_si256((__m256i*)t, r); for (int i = 0; i < 4; ++i) h = mix(h, t[i]);
  return h;
}
NOINLINE static u64 packed(void) {   // 128-bit integer SIMD
  __m128i a = _mm_set_epi64x(next(), next()), b = _mm_set_epi64x(next(), next()); u64 h = 6;
  for (int i = 0; i < 500; ++i) {
    a = _mm_add_epi16(a, _mm_shuffle_epi8(b, _mm_xor_si128(a, _mm_set1_epi8(0x0f))));
    b = _mm_xor_si128(_mm_mullo_epi32(a, b), _mm_packus_epi16(a, b));
    b = _mm_adds_epu8(b, _mm_madd_epi16(a, _mm_unpacklo_epi8(a, b))); a = _mm_sub_epi8(a, _mm_mulhi_epu16(b, a));
    h = mix(h, _mm_movemask_epi8(_mm_cmpgt_epi8(a, b))); h = mix(h, _mm_testz_si128(a, b)); h = mix(h, _mm_extract_epi16(a, 3));
    b = _mm_alignr_epi8(a, b, 5); a = _mm_sll_epi32(a, _mm_cvtsi32_si128(i & 7));
  }
  return mix(mix(h, _mm_cvtsi128_si64(a)), _mm_extract_epi64(b, 1));
}
// Where x86 and ARM disagree: overflow of float to integer, NaN in min/max, the sign of the default NaN, denormals.
#define SAY(name, value) host_report("corner_" name, value)
NOINLINE static void corners(void) {
  const double big = OPAQUE(1e300), nan = OPAQUE(__builtin_nan("")), zero = OPAQUE(0.0), one = OPAQUE(1.0), nz = OPAQUE(-0.0);
  SAY("trunc64_big", _mm_cvttsd_si64(_mm_set_sd(big))); SAY("trunc32_minus_big", (u32)_mm_cvttsd_si32(_mm_set_sd(-big))); SAY("trunc64_nan", _mm_cvttsd_si64(_mm_set_sd(nan)));
  SAY("round_2.5", (u32)_mm_cvtsd_si32(_mm_set_sd(OPAQUE(2.5)))); SAY("round_3.5", (u32)_mm_cvtsd_si32(_mm_set_sd(OPAQUE(3.5))));
  SAY("min_nan_one", bits(_mm_cvtsd_f64(_mm_min_sd(_mm_set_sd(nan), _mm_set_sd(one))))); SAY("min_one_nan", bits(_mm_cvtsd_f64(_mm_min_sd(_mm_set_sd(one), _mm_set_sd(nan)))));
  SAY("max_zero_nz", bits(_mm_cvtsd_f64(_mm_max_sd(_mm_set_sd(zero), _mm_set_sd(nz))))); SAY("max_nz_zero", bits(_mm_cvtsd_f64(_mm_max_sd(_mm_set_sd(nz), _mm_set_sd(zero)))));
  SAY("zero_over_zero", bits(zero / zero)); SAY("inf_minus_inf", bits(big * big - big * big)); SAY("nan_plus_one", bits(nan + one));
  SAY("denormal_half", bits(OPAQUE(5e-324) * OPAQUE(0.5))); SAY("denormal_result", bits(OPAQUE(2.3e-308) / OPAQUE(3.0))); SAY("denormal_float", bitsf((float)OPAQUE(1e-42)));
  SAY("nan_equal", nan == nan); SAY("nan_less", nan < one); SAY("nan_not_ge", !(nan >= one));
  __m128 v = _mm_set_ps(1e20f, -1e20f, 1.5f, -1.5f); __asm__("" : "+x"(v)); __m128i c = _mm_cvttps_epi32(v); SAY("trunc_ps_low", _mm_cvtsi128_si64(c)); SAY("trunc_ps_high", _mm_extract_epi64(c, 1));
  const unsigned csr = _mm_getcsr();   // rounding toward minus infinity, then back
  _mm_setcsr((csr & ~0x6000u) | 0x2000u); const double down = OPAQUE(one / OPAQUE(3.0)); const u32 downInt = OPAQUE((u32)_mm_cvtsd_si32(_mm_set_sd(OPAQUE(-2.5)))); _mm_setcsr(csr);
  SAY("round_down_third", bits(down)); SAY("round_down_-2.5", downInt); SAY("round_back_third", bits(one / OPAQUE(3.0))); SAY("mxcsr_control", csr & ~0x3fu);
}
NOINLINE static u64 x87(void) {   // values a double holds exactly: the recompiler keeps x87 registers as doubles
  long double s = 0; for (int i = 1; i <= 100; ++i) s += (long double)i * 0.5L; const double r = (double)(s * 4.0L - 1.0L);
  long double q = OPAQUE(81.0L); __asm__("fsqrt" : "+t"(q)); int64_t n = (int64_t)(q + 0.5L);
  return mix(mix(8, bits(r)), n);
}
// The same divisions and conversions in each rounding mode, with the mode changed between them: an optimiser that takes them for equal, or moves one
// across a change, gives the wrong digits. Then half floats, whose instruction carries a rounding mode of its own.
__attribute__((target("f16c"))) NOINLINE static void rounding(void) {
  static const char* const names[4] = {"rounding_near", "rounding_down", "rounding_up", "rounding_zero"};
  const unsigned csr = _mm_getcsr(); u64 h[4] = {15, 15, 15, 15};
  double a[8], b[8]; for (int i = 0; i < 8; ++i) { a[i] = (double)(int64_t)next(); b[i] = (double)(int64_t)(next() | 1); }
  for (int i = 0; i < 64; ++i) {
    const int m = i & 3; const double x = a[i & 7], y = b[i >> 3]; u64 q, n, f;
    _mm_setcsr((csr & ~0x6000u) | (u32)m << 13);
    q = bits(x / y); n = (u64)_mm_cvtsd_si64(_mm_set_sd(x / 0x1p40)); f = bitsf((float)x);
    _mm_setcsr(csr);
    h[m] = mix(mix(mix(h[m], q), n), f); h[0] = mix(h[0], bits(x / y));
  }
  for (int m = 0; m < 4; ++m) host_report(names[m], h[m]);
  const __m128 v = OPAQUE(_mm_set_ps(1.0003f, -1.0003f, 65519.0f, 1e-7f));
  host_report("half_near", _mm_cvtsi128_si64(_mm_cvtps_ph(v, 0))); host_report("half_down", _mm_cvtsi128_si64(_mm_cvtps_ph(v, 1)));
  host_report("half_up", _mm_cvtsi128_si64(_mm_cvtps_ph(v, 2))); host_report("half_zero", _mm_cvtsi128_si64(_mm_cvtps_ph(v, 3)));
  host_report("half_back", bitsf(_mm_cvtss_f32(_mm_div_ss(_mm_set_ss(OPAQUE(1.0f)), _mm_set_ss(OPAQUE(3.0f))))));
}
static u64 shared[2] __attribute__((aligned(16)));
NOINLINE static u64 atomics(void) {
  u64 h = 9; shared[0] = next(); shared[1] = next();
  for (int i = 0; i < 100; ++i) {
    h = mix(h, __atomic_fetch_add(&shared[0], 0x123456789ull * i, __ATOMIC_SEQ_CST)); h = mix(h, __atomic_exchange_n(&shared[1], h, __ATOMIC_SEQ_CST));
    u64 want = i & 1 ? shared[0] : 5; h = mix(h, __atomic_compare_exchange_n(&shared[0], &want, h, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)); h = mix(h, want);
    u64 lo = shared[0], hi = shared[1]; uint8_t ok;
    __asm__("lock cmpxchg16b %1; setz %0" : "=q"(ok), "+m"(*(unsigned __int128*)shared), "+a"(lo), "+d"(hi) : "b"(hi ^ i), "c"(lo + i) : "cc");
    h = mix(h, ok); uint8_t was; __asm__("lock btsq %2, %1; setc %0" : "=q"(was), "+m"(shared[0]) : "r"((u64)(i & 63)) : "cc"); h = mix(h, was);
  }
  return mix(mix(h, shared[0]), shared[1]);
}
static uint8_t text[4096], copy[4096 + 16];
NOINLINE static u64 strings(void) {   // rep string instructions, in both directions, and unaligned accesses
  for (int i = 0; i < 4096; ++i) text[i] = (uint8_t)(next() >> 13);
  void *d = copy + 3, *s = text + 1; u64 n = 4000;
  __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
  d = copy + 100; n = 50; __asm__ volatile("rep stosq" : "+D"(d), "+c"(n) : "a"(0x0102030405060708ull) : "memory");
  d = copy + 2100; s = copy + 2090; n = 300; __asm__ volatile("std; rep movsb; cld" : "+D"(d), "+S"(s), "+c"(n) : : "memory", "cc");
  u64 h = 10; for (int i = 0; i < 4000; i += 7) { u64 v; __builtin_memcpy(&v, copy + i, 8); h = mix(h, v); }
  return h;
}
__attribute__((target("sse4.2"))) NOINLINE static void sse42(void) {   // string compares and crc32, one result for each form
  u64 h[8]; for (int k = 0; k < 8; ++k) h[k] = 14;
  for (int i = 0; i < 300; ++i) {
    __m128i a = _mm_and_si128(_mm_set_epi64x(next(), next()), _mm_set1_epi8(7)), b = _mm_and_si128(_mm_set_epi64x(next(), next()), _mm_set1_epi8(7));
    h[0] = mix(h[0], _mm_cmpistri(a, b, 0x00)); h[1] = mix(h[1], _mm_cmpistri(a, b, 0x0c)); h[2] = mix(h[2], _mm_cmpistrc(a, b, 0x18)); h[3] = mix(h[3], _mm_cmpistrz(a, b, 0x08));
    h[4] = mix(h[4], _mm_cmpestri(a, i & 15, b, 16 - (i & 7), 0x44)); h[5] = mix(h[5], _mm_cvtsi128_si64(_mm_cmpistrm(a, b, 0x40)));
    h[6] = mix(h[6], _mm_crc32_u64(h[6], next())); h[7] = mix(h[7], _mm_crc32_u8((u32)h[7], (uint8_t)i));
  }
  host_report("cmpistri_any", h[0]); host_report("cmpistri_ordered", h[1]); host_report("cmpistrc_each", h[2]); host_report("cmpistrz_each", h[3]);
  host_report("cmpestri_ranges", h[4]); host_report("cmpistrm_mask", h[5]); host_report("crc32_u64", h[6]); host_report("crc32_u8", h[7]);
}
NOINLINE static void masked(void) {   // accesses to chosen elements only
  static u32 from[16] __attribute__((aligned(32))), to[16] __attribute__((aligned(32))); static uint8_t bytes[32] __attribute__((aligned(16))); u64 h = 15, g = 16;
  for (int i = 0; i < 16; ++i) { from[i] = (u32)next(); to[i] = (u32)i; }
  for (int i = 0; i < 64; ++i) {
    const __m256i m = _mm256_set_epi64x((int64_t)next(), (int64_t)next(), (int64_t)next(), (int64_t)next()); const __m128i n = _mm_set_epi64x((int64_t)next(), (int64_t)next());
    const int at = i & 7; u32 got[8];
    _mm256_storeu_ps((float*)got, _mm256_maskload_ps((const float*)(from + at), m)); for (int k = 0; k < 8; ++k) h = mix(h, got[k]);
    _mm256_storeu_pd((double*)got, _mm256_maskload_pd((const double*)(const void*)(from + at), m)); for (int k = 0; k < 8; ++k) h = mix(h, got[k]);
    __m256 wide = _mm256_castps128_ps256(_mm_maskload_ps((const float*)(from + at), n)); __asm__("" : "+x"(wide)); _mm256_storeu_ps((float*)got, wide); for (int k = 0; k < 4; ++k) h = mix(h, got[k]);
    _mm256_maskstore_ps((float*)(to + at), m, _mm256_loadu_ps((const float*)(from + 7 - at))); for (int k = 0; k < 16; ++k) g = mix(g, to[k]);
    _mm_maskstore_pd((double*)(void*)(to + at), n, _mm_loadu_pd((const double*)(const void*)(from + at))); for (int k = 0; k < 16; ++k) g = mix(g, to[k]);
    _mm_maskmoveu_si128(_mm_xor_si128(n, _mm_set1_epi8(0x55)), n, (char*)bytes + (i & 15)); for (int k = 0; k < 32; k += 8) { u64 v; __builtin_memcpy(&v, bytes + k, 8); g = mix(g, v); }
  }
  host_report("masked_loads", h); host_report("masked_stores", g);
}
// Plain numbers that look like addresses of this image at the recompiler's first lift base (on a Mac; run.py gives another one on Linux).
#ifndef LIFT_BASE
#define LIFT_BASE 0x3a7700000000ull
#endif
NOINLINE static u64 lookalike(u64 x) { return (x ^ (LIFT_BASE + 2)) + (LIFT_BASE + 0x100); }
NOINLINE static u64 sum7(u64 a, u64 b, u64 c, u64 d, u64 e, u64 f, u64 g, u64 h) { return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h; }

EXPORT void _start(void) {
  host_report("integers", integers()); host_report("carry", carry()); host_report("switches", switches(5000)); host_report("indirect", indirect());
  host_report("ackermann", ackermann(2, 300)); host_report("vectors", vectors()); host_report("packed", packed()); corners(); rounding();
  host_report("x87", x87()); host_report("atomics", atomics()); host_report("strings", strings()); sse42(); masked(); host_report("lookalike", lookalike(OPAQUE(77ull)));
  host_report("stack_args", sum7(next(), next(), next(), next(), next(), next(), next(), next()));
  host_report("host_int", host_mix(1, next(), 3, next(), 5, next())); host_report("host_float", bits(host_scale(OPAQUE(1.1), 3.7)));
  host_report_mem("mem_floats", fb, sizeof fb); host_report_mem("mem_copy", copy, sizeof copy);
}
