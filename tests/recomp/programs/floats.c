// SPDX-License-Identifier: GPL-3.0-or-later
// Program "floats": where x86-64 and ARM64 floating point can differ. AVX lanes and upper halves, NaNs, signed zeros, rounding modes, denormals, x87.
// Every value is what the manuals of Intel and AMD both define: no approximations (rcpps, fsin), no undefined flags. floats.py lists the known differences.
#include "guest.h"

static char title[64];
static const char* name3(const char* a, const char* b, const char* c) {
  char* o = title; const char* part[3] = {a, b, c};
  for (int k = 0; k < 3; ++k) { if (k && *part[k]) *o++ = '_'; for (const char* s = part[k]; *s; ++s) *o++ = *s; }
  *o = 0; return title;
}
#define SAY(a, b, c, v) do { const u64 v_ = (v); host_report(name3(a, b, c), v_); } while (0)
static double num(u64 v) { double d; __builtin_memcpy(&d, &v, 8); return d; }
static void mxcsr(u32 v) { __asm__ volatile("ldmxcsr %0" : : "m"(v) : "memory"); }
static u32 get_mxcsr(void) { u32 v; __asm__ volatile("stmxcsr %0" : "=m"(v) : : "memory"); return v; }
static void fcw(uint16_t v) { __asm__ volatile("fldcw %0" : : "m"(v) : "memory"); }
#define CSR 0x1f80u
#define FCW 0x037f
static const char* const modes[4] = {"near", "down", "up", "zero"};
static const char* const digits[8] = {"0", "1", "2", "3", "4", "5", "6", "7"};
// r = a op b, in the two-operand form of SSE: a is the first source and the destination
#define OP2(op, type, a, b) ({ type r_ = (a); const type b_ = (b); __asm__ volatile(op " %1, %0" : "+x"(r_) : "x"(b_) : "memory"); r_; })
#define OP1(op, to, type, a) ({ to r_; const type a_ = (a); __asm__ volatile(op " %1, %0" : "=x"(r_) : "x"(a_) : "memory"); r_; })
#define TOINT(op, to, type, a) ({ to r_; const type a_ = (a); __asm__ volatile(op " %1, %0" : "=r"(r_) : "x"(a_) : "memory"); (u64)r_; })

// ---------------------------------------------------------------- AVX lanes. ymm0 and ymm1 are the inputs, ymm2 the result and old value.
static const struct { float a[8], b[8]; u32 c[8]; } in __attribute__((aligned(32))) = {{1.5f, -2.25f, 3e5f, -0.0f, 7.0f, 1e-3f, -8.5f, 100.0f}, {2, 3, -4, 0.5f, -6, 7.25f, 8, -9},
  {0x11111111, 0x82222222, 0x33333333, 0x84444444, 0x55555555, 0x86666666, 0x77777777, 0x88888888}};
static u64 out[4] __attribute__((aligned(32)));
static void put(const char* group, const char* what) { for (int k = 0; k < 4; ++k) SAY(group, what, digits[k], out[k]); }
#define YMM(group, what, code) \
  __asm__ volatile("vmovaps %1, %%ymm0\n vmovaps %2, %%ymm1\n vmovaps %3, %%ymm2\n" code "\n vmovaps %%ymm2, %0" : "=m"(out) : "m"(in.a), "m"(in.b), "m"(in.c), "a"(0x123456789abcdef0ull) : "ymm0", "ymm1", "ymm2", "ymm3", "cc", "memory"); put(group, what)
__attribute__((naked, noinline, used)) static void callee_clears(void) { __asm__("vmovaps %xmm0, %xmm2\n ret"); }
__attribute__((naked, noinline, used)) static void callee_keeps(void) { __asm__("addps %xmm1, %xmm2\n ret"); }
__attribute__((naked, noinline, used)) static void callee_fills(void) { __asm__("vaddps %ymm1, %ymm0, %ymm2\n ret"); }
NOINLINE static void upper_halves(void) {
#define CLEAR(what, code) YMM("avx_clears", what, code)
#define KEEP(what, code) YMM("sse_keeps", what, code)
  CLEAR("vaddps", "vaddps %%xmm1, %%xmm0, %%xmm2"); CLEAR("vaddsd", "vaddsd %%xmm1, %%xmm0, %%xmm2"); CLEAR("vmovaps", "vmovaps %%xmm0, %%xmm2"); CLEAR("vmovaps_self", "vmovaps %%xmm2, %%xmm2");
  CLEAR("vmovss_reg", "vmovss %%xmm1, %%xmm0, %%xmm2"); CLEAR("vmovsd_reg", "vmovsd %%xmm1, %%xmm0, %%xmm2"); CLEAR("vmovss_mem", "vmovss %1, %%xmm2"); CLEAR("vmovsd_mem", "vmovsd %1, %%xmm2");
  CLEAR("vmovd", "vmovd %%eax, %%xmm2"); CLEAR("vmovq", "vmovq %%rax, %%xmm2"); CLEAR("vmovq_reg", "vmovq %%xmm0, %%xmm2"); CLEAR("vmovdqu_mem", "vmovdqu 4+%1, %%xmm2");
  CLEAR("vpinsrd", "vpinsrd $1, %%eax, %%xmm0, %%xmm2"); CLEAR("vinsertps", "vinsertps $0x9a, %%xmm1, %%xmm0, %%xmm2"); CLEAR("vpaddd", "vpaddd %%xmm1, %%xmm2, %%xmm2"); CLEAR("vpshufb", "vpshufb %%xmm1, %%xmm0, %%xmm2");
  CLEAR("vpxor", "vpxor %%xmm2, %%xmm2, %%xmm2"); CLEAR("vcvtsi2sd", "vcvtsi2sd %%rax, %%xmm0, %%xmm2"); CLEAR("vcvtss2sd", "vcvtss2sd %%xmm1, %%xmm0, %%xmm2"); CLEAR("vcvtpd2ps", "vcvtpd2ps %%ymm0, %%xmm2");
  CLEAR("vcvttpd2dq", "vcvttpd2dq %%ymm0, %%xmm2"); CLEAR("vextractf128", "vextractf128 $1, %%ymm0, %%xmm2"); CLEAR("vmovlps", "vmovlps %2, %%xmm0, %%xmm2"); CLEAR("vmovhps", "vmovhps %2, %%xmm0, %%xmm2");
  CLEAR("vmovhlps", "vmovhlps %%xmm1, %%xmm0, %%xmm2"); CLEAR("vpalignr", "vpalignr $5, %%xmm1, %%xmm0, %%xmm2"); CLEAR("vpsrldq", "vpsrldq $3, %%xmm0, %%xmm2"); CLEAR("vsqrtss", "vsqrtss %%xmm1, %%xmm0, %%xmm2");
  CLEAR("vroundsd", "vroundsd $1, %%xmm1, %%xmm0, %%xmm2"); CLEAR("vblendvps", "vblendvps %%xmm2, %%xmm1, %%xmm0, %%xmm2"); CLEAR("vbroadcastss", "vbroadcastss %1, %%xmm2"); CLEAR("vmaskmovps", "vmaskmovps %1, %%xmm2, %%xmm2");
  CLEAR("vzeroupper", "vzeroupper"); CLEAR("vzeroall", "vzeroall"); CLEAR("in_callee", "call callee_clears"); CLEAR("not_in_callee", "call callee_fills");
  KEEP("addps", "addps %%xmm1, %%xmm2"); KEEP("addsd", "addsd %%xmm1, %%xmm2"); KEEP("movaps", "movaps %%xmm0, %%xmm2"); KEEP("movss_reg", "movss %%xmm0, %%xmm2"); KEEP("movsd_reg", "movsd %%xmm0, %%xmm2");
  KEEP("movss_mem", "movss %1, %%xmm2"); KEEP("movsd_mem", "movsd %1, %%xmm2"); KEEP("movd", "movd %%eax, %%xmm2"); KEEP("movq", "movq %%rax, %%xmm2"); KEEP("movq_reg", "movq %%xmm0, %%xmm2");
  KEEP("cvtsi2sd", "cvtsi2sd %%rax, %%xmm2"); KEEP("cvtss2sd", "cvtss2sd %%xmm0, %%xmm2"); KEEP("cvtps2pd", "cvtps2pd %%xmm0, %%xmm2"); KEEP("paddd", "paddd %%xmm0, %%xmm2"); KEEP("pxor", "pxor %%xmm2, %%xmm2");
  KEEP("pshufd", "pshufd $0x1b, %%xmm0, %%xmm2"); KEEP("sqrtsd", "sqrtsd %%xmm1, %%xmm2"); KEEP("movlps", "movlps %1, %%xmm2"); KEEP("movhps", "movhps %1, %%xmm2"); KEEP("movhlps", "movhlps %%xmm1, %%xmm2");
  KEEP("pinsrd", "pinsrd $2, %%eax, %%xmm2"); KEEP("pslldq", "pslldq $3, %%xmm2"); KEEP("haddps", "haddps %%xmm1, %%xmm2"); KEEP("roundsd", "roundsd $2, %%xmm1, %%xmm2"); KEEP("in_callee", "call callee_keeps");
}
NOINLINE static void lanes(void) {
#define LANE(what, code) YMM("avx_lanes", what, code)
  LANE("vinsertf128_1", "vinsertf128 $1, %%xmm1, %%ymm0, %%ymm2"); LANE("vinsertf128_0", "vinsertf128 $0, %1, %%ymm1, %%ymm2"); LANE("vperm2f128_20", "vperm2f128 $0x20, %%ymm1, %%ymm0, %%ymm2");
  LANE("vperm2f128_31", "vperm2f128 $0x31, %%ymm1, %%ymm0, %%ymm2"); LANE("vperm2f128_03", "vperm2f128 $0x03, %%ymm1, %%ymm0, %%ymm2"); LANE("vperm2f128_81", "vperm2f128 $0x81, %%ymm1, %%ymm0, %%ymm2");
  LANE("vperm2f128_08", "vperm2f128 $0x08, %%ymm1, %%ymm0, %%ymm2"); LANE("vpermilps", "vpermilps $0x6c, %%ymm0, %%ymm2"); LANE("vpermilps_reg", "vpermilps %%ymm2, %%ymm0, %%ymm2"); LANE("vpermilpd", "vpermilpd $0x6, %%ymm0, %%ymm2");
  LANE("vpermilpd_reg", "vpermilpd %%ymm2, %%ymm0, %%ymm2"); LANE("vshufps", "vshufps $0x4e, %%ymm1, %%ymm0, %%ymm2"); LANE("vshufpd", "vshufpd $0x9, %%ymm1, %%ymm0, %%ymm2"); LANE("vunpcklps", "vunpcklps %%ymm1, %%ymm0, %%ymm2");
  LANE("vunpckhps", "vunpckhps %%ymm1, %%ymm0, %%ymm2"); LANE("vunpckhpd", "vunpckhpd %%ymm1, %%ymm0, %%ymm2"); LANE("vhaddps", "vhaddps %%ymm1, %%ymm0, %%ymm2"); LANE("vhsubps", "vhsubps %%ymm1, %%ymm0, %%ymm2");
  LANE("vaddsubps", "vaddsubps %%ymm1, %%ymm0, %%ymm2"); LANE("vdpps", "vdpps $0xb9, %%ymm1, %%ymm0, %%ymm2"); LANE("vblendps", "vblendps $0xa5, %%ymm1, %%ymm0, %%ymm2"); LANE("vblendvps", "vblendvps %%ymm2, %%ymm1, %%ymm0, %%ymm2");
  LANE("vbroadcastf128", "vbroadcastf128 16+%1, %%ymm2"); LANE("vbroadcastsd", "vbroadcastsd 8+%1, %%ymm2"); LANE("vmovddup", "vmovddup %%ymm0, %%ymm2"); LANE("vmovsldup", "vmovsldup %%ymm0, %%ymm2"); LANE("vmovshdup", "vmovshdup %%ymm0, %%ymm2");
  LANE("vandnps", "vandnps %%ymm1, %%ymm0, %%ymm2"); LANE("vcmpltps", "vcmpltps %%ymm1, %%ymm0, %%ymm2"); LANE("vroundps", "vroundps $1, %%ymm0, %%ymm2"); LANE("vcvtps2dq", "vcvtps2dq %%ymm0, %%ymm2"); LANE("vcvtdq2ps", "vcvtdq2ps %%ymm2, %%ymm2");
  LANE("vcvtps2pd", "vcvtps2pd %%xmm0, %%ymm2"); LANE("vcvtdq2pd", "vcvtdq2pd %%xmm2, %%ymm2"); LANE("vminps", "vminps %%ymm1, %%ymm0, %%ymm2"); LANE("vmaxpd", "vmaxpd %%ymm1, %%ymm0, %%ymm2"); LANE("vmaskmovps", "vmaskmovps 32+%1, %%ymm2, %%ymm2");
  LANE("vmovups_split", "vmovups 12+%1, %%ymm2"); LANE("vextract_store", "vmovaps %%ymm0, %%ymm2\n vextractf128 $1, %%ymm1, %0\n vinsertf128 $1, %0, %%ymm2, %%ymm2");
  {
    u64 zf, cf; __asm__ volatile("vmovaps %2, %%ymm0\n vmovaps %3, %%ymm1\n vtestps %%ymm1, %%ymm0\n setz %b0\n setc %b1\n movzbl %b0, %k0\n movzbl %b1, %k1" : "=&r"(zf), "=&r"(cf) : "m"(in.a), "m"(in.c) : "ymm0", "ymm1", "cc");
    SAY("avx_lanes", "vtestps", "", zf << 4 | cf);
  }
}

// ---------------------------------------------------------------- NaNs: which one comes out, with which sign and payload
static const struct { const char* name; u64 d; u32 s; } nans[] = {{"q", 0x7ff8000000111000ull, 0x7fc01110}, {"nq", 0xfff8000022200000ull, 0xffc02220}, {"s", 0x7ff4000033300000ull, 0x7fa03330}, {"one", 0x3ff0000000000000ull, 0x3f800000}};
static float numf(u32 v) { float f; __builtin_memcpy(&f, &v, 4); return f; }
NOINLINE static void nan_operands(void) {
  for (int a = 0; a < 4; ++a) for (int b = 0; b < 4; ++b) {
    if (a == 3 && b == 3) continue;
    char pair[16]; char* o = pair; for (const char* s = nans[a].name; *s; ++s) *o++ = *s; *o++ = '_'; for (const char* s = nans[b].name; *s; ++s) *o++ = *s; *o = 0;
    const double p = num(nans[a].d), q = num(nans[b].d); const float e = numf(nans[a].s), f = numf(nans[b].s);
#define BOTH(op) SAY("nan", op "sd", pair, bits(OP2(op "sd", double, p, q))); SAY("nan", op "ss", pair, bitsf(OP2(op "ss", float, e, f)))
    BOTH("add"); BOTH("sub"); BOTH("mul"); BOTH("div"); BOTH("min"); BOTH("max");
  }
  for (int a = 0; a < 3; ++a) {
    const double p = num(nans[a].d); const float e = numf(nans[a].s);
    SAY("nan", "sqrtsd", nans[a].name, bits(OP1("sqrtsd", double, double, p))); SAY("nan", "cvtsd2ss", nans[a].name, bitsf(OP1("cvtsd2ss", float, double, p))); SAY("nan", "cvtss2sd", nans[a].name, bits(OP1("cvtss2sd", double, float, e)));
    SAY("nan", "cvtsd2si", nans[a].name, TOINT("cvtsd2si", int64_t, double, p)); SAY("nan", "cvttss2si", nans[a].name, TOINT("cvttss2si", u32, float, e)); SAY("nan", "roundsd", nans[a].name, bits(OP1("roundsd $1,", double, double, p)));
  }
}
NOINLINE static void nan_made(void) {   // no NaN goes in, one comes out: x86's has the sign bit set
  const double zero = 0, inf = num(0x7ff0000000000000ull), minus = -1; const float zf = 0, inff = numf(0x7f800000), minusf = -1;
  SAY("nan_made", "divsd", "", bits(OP2("divsd", double, zero, zero))); SAY("nan_made", "divsd_inf", "", bits(OP2("divsd", double, inf, inf))); SAY("nan_made", "subsd", "", bits(OP2("subsd", double, inf, inf)));
  SAY("nan_made", "mulsd", "", bits(OP2("mulsd", double, inf, zero))); SAY("nan_made", "sqrtsd", "", bits(OP1("sqrtsd", double, double, minus))); SAY("nan_made", "divss", "", bitsf(OP2("divss", float, zf, zf)));
  SAY("nan_made", "subss", "", bitsf(OP2("subss", float, inff, inff))); SAY("nan_made", "mulss", "", bitsf(OP2("mulss", float, zf, inff))); SAY("nan_made", "sqrtss", "", bitsf(OP1("sqrtss", float, float, minusf)));
  __asm__ volatile("vxorps %%ymm0, %%ymm0, %%ymm0\n vdivps %%ymm0, %%ymm0, %%ymm1\n vmovaps %%ymm1, %0" : "=m"(out) : : "ymm0", "ymm1"); put("nan_made", "vdivps");
  __asm__ volatile("vxorps %%ymm0, %%ymm0, %%ymm0\n vdivps %%ymm0, %%ymm0, %%ymm1\n vmovmskps %%ymm1, %%eax\n movl %%eax, %0" : "=m"(*(u32*)out) : : "ymm0", "ymm1", "eax"); SAY("nan_made", "sign_mask", "", (u32)out[0]);
}
NOINLINE static void nan_compares(void) {
  const double v[4] = {1, num(nans[0].d), -0.0, 0.0};
  for (int a = 0; a < 4; ++a) for (int b = a == 1 ? 0 : 1; b < 4; b += 1) {
    uint8_t z, p, c; char pair[8] = {"1nmz"[a], '_', "1nmz"[b], 0};
    __asm__ volatile("ucomisd %4, %3\n setz %0\n setp %1\n setc %2" : "=&q"(z), "=&q"(p), "=&q"(c) : "x"(v[a]), "x"(v[b]) : "cc"); SAY("compare", "ucomisd", pair, (u64)(z << 8 | p << 4 | c));
    u64 all = 0;
#define C1(k) { double t; __asm__ volatile("vcmpsd $" #k ", %2, %1, %0" : "=x"(t) : "x"(v[a]), "x"(v[b])); all |= (bits(t) & 1) << k; }
#define C8(a, b, c, d, e, f, g, h) C1(a) C1(b) C1(c) C1(d) C1(e) C1(f) C1(g) C1(h)
    C8(0, 1, 2, 3, 4, 5, 6, 7) C8(8, 9, 10, 11, 12, 13, 14, 15) C8(16, 17, 18, 19, 20, 21, 22, 23) C8(24, 25, 26, 27, 28, 29, 30, 31)
    SAY("compare", "vcmpsd_all", pair, all);
  }
}

// ---------------------------------------------------------------- signed zeros and rounding modes
NOINLINE static void zeros(void) {
  const double z = 0.0, m = -0.0, one = 1;
  SAY("zero", "min_z_m", "", bits(OP2("minsd", double, z, m))); SAY("zero", "min_m_z", "", bits(OP2("minsd", double, m, z))); SAY("zero", "max_z_m", "", bits(OP2("maxsd", double, z, m))); SAY("zero", "max_m_z", "", bits(OP2("maxsd", double, m, z)));
  SAY("zero", "sqrt_m", "", bits(OP1("sqrtsd", double, double, m))); SAY("zero", "div_one_m", "", bits(OP2("divsd", double, one, m))); SAY("zero", "mul_m_one", "", bits(OP2("mulsd", double, m, one)));
  SAY("zero", "add_m_m", "", bits(OP2("addsd", double, m, m))); SAY("zero", "sub_m_z", "", bits(OP2("subsd", double, m, z))); SAY("zero", "round_-0.3", "", bits(OP1("roundsd $0,", double, double, -0.3)));
  SAY("zero", "ceil_-0.3", "", bits(OP1("roundsd $2,", double, double, -0.3))); SAY("zero", "to_float", "", bitsf(OP1("cvtsd2ss", float, double, m))); SAY("zero", "small_to_float", "", bitsf(OP1("cvtsd2ss", float, double, -1e-300)));
  SAY("zero", "to_int", "", TOINT("cvttsd2si", int64_t, double, m));
}
NOINLINE static double divide(double a, double b) { return OP2("divsd", double, a, b); }
NOINLINE static void rounding(void) {
  const double third = 3, one = 1, tenth = 0.1, two = 2, tiny = num(0x3c90000000000000ull); const float thirdf = 3, onef = 1, twof = 2;
  static const float ps[8] __attribute__((aligned(32))) = {2.5f, 3.5f, -2.5f, -3.5f, 0.5f, -0.5f, 1e9f, 2.4999998f}; static const u32 whole[8] __attribute__((aligned(32))) = {0x7fffffff, 0x80000001, 16777217, 16777219, 33554435, 3, 0xffffffff, 0xfeffffff};
  for (u32 m = 0; m < 4; ++m) {
    const char* const w = modes[m]; mxcsr(CSR | m << 13);
#define KEEPER(what, v) { const u64 got = (v); mxcsr(CSR); SAY("round", what, w, got); mxcsr(CSR | m << 13); }
    KEEPER("divsd", bits(OP2("divsd", double, one, third))); KEEPER("divsd_minus", bits(OP2("divsd", double, -one, third))); KEEPER("addsd", bits(OP2("addsd", double, one, tiny))); KEEPER("subsd", bits(OP2("subsd", double, one, tiny)));
    KEEPER("mulsd", bits(OP2("mulsd", double, tenth, tenth))); KEEPER("sqrtsd", bits(OP1("sqrtsd", double, double, two))); KEEPER("divss", bitsf(OP2("divss", float, onef, thirdf))); KEEPER("sqrtss", bitsf(OP1("sqrtss", float, float, twof)));
    KEEPER("cvtsd2ss", bitsf(OP1("cvtsd2ss", float, double, tenth))); KEEPER("cvtsd2si_2.5", TOINT("cvtsd2si", int64_t, double, 2.5)); KEEPER("cvtsd2si_-2.5", TOINT("cvtsd2si", int64_t, double, -2.5));
    KEEPER("cvttsd2si_2.9", TOINT("cvttsd2si", int64_t, double, 2.9)); KEEPER("cvtss2si_3.5", TOINT("cvtss2si", u32, float, 3.5f));
    KEEPER("cvtsi2sd", ({ double d = 0; __asm__ volatile("cvtsi2sdq %1, %0" : "+x"(d) : "r"(0x7ffffffffffffdffull) : "memory"); bits(d); })); KEEPER("cvtsi2ss", ({ float d = 0; __asm__ volatile("cvtsi2ssl %1, %0" : "+x"(d) : "r"(16777219) : "memory"); (u64)bitsf(d); }));
    KEEPER("roundsd_current", bits(OP1("roundsd $4,", double, double, 2.5))); KEEPER("roundsd_down", bits(OP1("roundsd $1,", double, double, 2.5))); KEEPER("x_minus_x", bits(OP2("subsd", double, third, third))); KEEPER("z_plus_m", bits(OP2("addsd", double, 0.0, -0.0)));
    KEEPER("overflow", bits(OP2("mulsd", double, 1e300, 1e300))); KEEPER("overflow_minus", bits(OP2("mulsd", double, -1e300, 1e300))); KEEPER("across_call", bits(divide(one, third))); KEEPER("across_host_call", bits(host_scale(tenth, third)));
    KEEPER("mxcsr", get_mxcsr() & ~0x3fu);
    __asm__ volatile("vcvtps2dq %1, %%ymm0\n vmovaps %%ymm0, %0" : "=m"(out) : "m"(ps) : "ymm0"); mxcsr(CSR); put((const char*[4]){"round_vcvtps2dq_near", "round_vcvtps2dq_down", "round_vcvtps2dq_up", "round_vcvtps2dq_zero"}[m], "lane"); mxcsr(CSR | m << 13);
    __asm__ volatile("vcvtdq2ps %1, %%ymm0\n vmovaps %%ymm0, %0" : "=m"(out) : "m"(whole) : "ymm0"); mxcsr(CSR); put((const char*[4]){"round_vcvtdq2ps_near", "round_vcvtdq2ps_down", "round_vcvtdq2ps_up", "round_vcvtdq2ps_zero"}[m], "lane");
  }
  SAY("round", "back", "", bits(divide(one, third)));
}
// Denormals: MXCSR has one switch for results (FTZ, 0x8000) and one for operands (DAZ, 0x40), and x87 has neither. The PS4's fibers start with both on.
NOINLINE static void denormals(void) {
  static const struct { const char* name; u32 bits; } sets[4] = {{"off", 0}, {"ftz", 0x8000}, {"daz", 0x40}, {"both", 0x8040}};
  const double tiny = num(0x0008000000000000ull), least = num(0x0010000000000000ull), half = 0.5; const float tinyf = numf(0x00400000), leastf = numf(0x00800000), halff = 0.5f;
  for (int k = 0; k < 4; ++k) {
    const char* const w = sets[k].name;
#define UNDER(what, v) { mxcsr(CSR | sets[k].bits); const u64 got = (v); mxcsr(CSR); SAY("denormal", what, w, got); }
    UNDER("operand", bits(OP2("mulsd", double, tiny, 4.0))); UNDER("result", bits(OP2("mulsd", double, least, half))); UNDER("result_minus", bits(OP2("mulsd", double, -least, half))); UNDER("add", bits(OP2("addsd", double, tiny, least)));
    UNDER("operand_float", bitsf(OP2("mulss", float, tinyf, 4.0f))); UNDER("result_float", bitsf(OP2("mulss", float, leastf, 0.5f))); UNDER("widen", bits(OP1("cvtss2sd", double, float, tinyf))); UNDER("narrow", bitsf(OP1("cvtsd2ss", float, double, 1e-40)));
    UNDER("sqrt", bits(OP1("sqrtsd", double, double, tiny))); UNDER("move", bits(OP1("movapd", double, double, tiny)));
    UNDER("equals_zero", ({ uint8_t e; __asm__ volatile("ucomisd %2, %1\n sete %0" : "=q"(e) : "x"(tiny), "x"(0.0) : "cc", "memory"); (u64)e; }));
    // rounds up to the least normal number: x86 looks at the rounded result, which is not tiny
    UNDER("rounds_to_normal", bits(OP2("mulsd", double, num(0x0010000000000001ull), num(0x3feffffffffffffeull)))); UNDER("rounds_from_below", bits(OP2("mulsd", double, num(0x0010000000000000ull), num(0x3fefffffffffffffull))));
    UNDER("x87_result", ({ double r = least; __asm__ volatile("fldl %0\n fmuls %1\n fstpl %0" : "+m"(r) : "m"(halff) : "st", "memory"); bits(r); }));
  }
}

// ---------------------------------------------------------------- x87
typedef struct __attribute__((packed)) { u64 sig; uint16_t top; } Tbyte;
static double dd[4]; static float ff; static Tbyte tt; static int64_t ii; static int32_t i4; static int16_t i2;
#define X87(code) __asm__ volatile(code : "+m"(dd[0]), "+m"(dd[1]), "+m"(dd[2]), "+m"(ff), "+m"(tt), "+m"(ii), "+m"(i4), "+m"(i2) : : "ax", "cc", "memory", "st", "st(1)", "st(2)", "st(3)", "st(4)", "st(5)", "st(6)", "st(7)")
#define RESULT(what, code, v) { X87(code); SAY("x87", what, "", v); }
#define DOUBLE(what, a, b, code) { dd[0] = (a); dd[1] = (b); RESULT(what, code "\n fstpl %2", bits(dd[2])); }
#define TEN(what, a, b, code) { dd[0] = (a); dd[1] = (b); X87(code "\n fstpt %4"); SAY("x87", what, "sig", tt.sig); SAY("x87", what, "top", tt.top); }
#define TWO "fldl %0\n fldl %1\n "
NOINLINE static void x87(void) {
  const double nz = -0.0, inf = num(0x7ff0000000000000ull);
  // what a double holds exactly, or the program asked to round to one
  DOUBLE("add", 1.5, 2.25, TWO "faddp"); DOUBLE("divide", 1, 3, TWO "fdivrp"); DOUBLE("sqrt", 2, 0, "fldl %0\n fsqrt"); DOUBLE("chs_zero", 0.0, 0, "fldl %0\n fchs"); DOUBLE("abs_minus_zero", nz, 0, "fldl %0\n fabs"); DOUBLE("add_minus_zeros", nz, nz, TWO "faddp");
  DOUBLE("divide_by_minus_zero", 1, nz, TWO "fdivrp"); DOUBLE("rndint_2.5", 2.5, 0, "fldl %0\n frndint"); DOUBLE("rndint_-0.3", -0.3, 0, "fldl %0\n frndint"); DOUBLE("prem", 17.5, 4, "fldl %1\n fldl %0\n fprem\n fstp %%st(1)");
  DOUBLE("prem1", 19, 4, "fldl %1\n fldl %0\n fprem1\n fstp %%st(1)"); DOUBLE("scale", 1.25, 5.9, "fldl %1\n fldl %0\n fscale\n fstp %%st(1)"); DOUBLE("log2_8", 1, 8, TWO "fyl2x"); DOUBLE("atan_0", 0, 1, TWO "fpatan"); DOUBLE("pi", 0, 0, "fldpi");
  DOUBLE("denormal", num(1), 2, TWO "fmulp"); DOUBLE("cmov_nan", 1, num(nans[0].d), "fldl %0\n fldl %1\n fucomi %%st(1), %%st\n fcmovu %%st(1), %%st\n fstp %%st(1)");
  ff = 1.1f; RESULT("float_to_double", "flds %3\n fstpl %2", bits(dd[2])); dd[0] = 1.1; RESULT("double_to_float", "fldl %0\n fstps %3", bitsf(ff));
  // more than a double holds: x87 registers have 64 bits of significand and a larger exponent
  TEN("third_64_bits", 1, 3, TWO "fdivrp"); TEN("pi_64_bits", 0, 0, "fldpi"); tt.sig = 0xc90fdaa22168c235ull; tt.top = 0x4000; TEN("load_store_80", 0, 0, "fldt %4"); tt.sig = 0x8000000000000001ull; tt.top = 0x3fff; TEN("load_store_80_low_bit", 0, 0, "fldt %4");
  DOUBLE("one_plus_2^-60_minus_one", 1, num(0x3c30000000000000ull), TWO "faddp\n fld1\n fsubrp %%st, %%st(1)"); DOUBLE("overflow_and_back", 1e300, 1e300, TWO "fmulp\n fldl %1\n fdivrp %%st, %%st(1)");
  DOUBLE("double_rounding", 1, num(0x3ca0020000000000ull), TWO "faddp");
  ii = 0x7fffffffffffffffll; RESULT("copy_int64_max", "fildq %5\n fistpq %5", (u64)ii); ii = 0x0020000000000001ll; RESULT("copy_int64_2^53+1", "fildq %5\n fistpq %5", (u64)ii); ii = -0x123456789abcdefll; RESULT("copy_int64", "fildq %5\n fistpq %5", (u64)ii);
  ii = 0x0020000000000001ll; RESULT("int64_plus_one", "fildq %5\n fld1\n faddp\n fistpq %5", (u64)ii); ii = 123456789; RESULT("copy_int32_size", "fildq %5\n fistpq %5", (u64)ii);
  // precision control: a program that sets 53 bits gets a double's significand
  fcw(0x027f); TEN("third_53_bits", 1, 3, TWO "fdivrp"); TEN("third_minus_53_bits", -1, 3, TWO "fdivrp"); fcw(0x007f); TEN("third_24_bits", 1, 3, TWO "fdivrp"); fcw(FCW);
  // rounding control is x87's own: MXCSR does not change it, and it does not change SSE
  for (u32 m = 0; m < 4; ++m) {
    const char* const w = modes[m]; u64 v[8]; const uint16_t cw = (uint16_t)(0x027f | m << 10); double one = 1, three = 3;
    fcw(cw); dd[0] = 1; dd[1] = 3; X87(TWO "fdivrp\n fstpl %2"); v[0] = bits(dd[2]); dd[0] = 2.5; X87("fldl %0\n fistpl %6"); v[1] = (u32)i4; dd[0] = -2.5; X87("fldl %0\n fistpq %5"); v[2] = (u64)ii; X87("fldl %0\n frndint\n fstpl %2"); v[3] = bits(dd[2]);
    dd[0] = 2.9; X87("fldl %0\n fisttpq %5"); v[4] = (u64)ii; dd[0] = 0.1; X87("fldl %0\n fstps %3"); v[5] = bitsf(ff); v[6] = bits(OP2("divsd", double, one, three)); dd[0] = 5; X87("fldl %0\n fsubl %0\n fstpl %2"); v[7] = bits(dd[2]); fcw(FCW);
    static const char* const what[8] = {"round_divide", "round_fistp32", "round_fistp64", "round_frndint", "round_fisttp", "round_to_float", "round_sse_unchanged", "round_x_minus_x"};
    for (int k = 0; k < 8; ++k) SAY("x87", what[k], w, v[k]);
    fcw(0x027f); mxcsr(CSR | m << 13); dd[0] = 1; dd[1] = 3; X87(TWO "fdivrp\n fstpl %2"); mxcsr(CSR); fcw(FCW); SAY("x87", "mxcsr_round_unused", w, bits(dd[2]));
  }
  uint16_t cw = 0; __asm__ volatile("fnstcw %0" : "=m"(cw)); SAY("x87", "control_word", "", cw);
  // out of range, NaN
  dd[0] = 1e30; RESULT("fistp64_big", "fldl %0\n fistpq %5", (u64)ii); RESULT("fistp32_big", "fldl %0\n fistpl %6", (u32)i4); RESULT("fistp16_big", "fldl %0\n fistps %7", (uint16_t)i2); dd[0] = 70000; RESULT("fistp16_70000", "fldl %0\n fistps %7", (uint16_t)i2); dd[0] = 3e9; RESULT("fistp32_3e9", "fldl %0\n fistpl %6", (u32)i4);
  dd[0] = num(nans[0].d); RESULT("fistp64_nan", "fldl %0\n fistpq %5", (u64)ii); RESULT("fistp32_nan", "fldl %0\n fistpl %6", (u32)i4);
  DOUBLE("nan_made", 0, 0, TWO "fdivrp"); DOUBLE("nan_made_inf", inf, inf, "fldl %0\n fsubl %1"); DOUBLE("nan_made_sqrt", -1, 0, "fldl %0\n fsqrt"); DOUBLE("nan_kept", num(nans[1].d), 1, TWO "faddp"); DOUBLE("nan_signalling_loaded", num(nans[2].d), 0, "fldl %0");
  DOUBLE("nan_larger_significand", num(nans[0].d), num(nans[1].d), TWO "faddp"); DOUBLE("nan_larger_significand_swapped", num(nans[1].d), num(nans[0].d), TWO "faddp");
  static const double v[4] = {1, 2, -0.0, 0.0};
  for (int k = 0; k < 4; ++k) { dd[0] = v[k]; dd[1] = k == 3 ? num(nans[0].d) : v[(k + 1) & 3]; uint8_t z, p, c; __asm__ volatile("fldl %4\n fldl %3\n fucomip %%st(1), %%st\n fstp %%st(0)\n setz %0\n setp %1\n setc %2" : "=&q"(z), "=&q"(p), "=&q"(c) : "m"(dd[0]), "m"(dd[1]) : "cc", "st", "st(1)"); SAY("x87", "fucomip", digits[k], (u64)(z << 8 | p << 4 | c));
    uint16_t sw; __asm__ volatile("fldl %2\n fldl %1\n fucompp\n fnstsw %0" : "=a"(sw) : "m"(dd[0]), "m"(dd[1]) : "st", "st(1)"); SAY("x87", "fnstsw_compare", digits[k], sw & 0x4500); }
  uint16_t sw; __asm__ volatile("fnclex\n fld1\n fldz\n fnstsw %0\n fstp %%st(0)\n fstp %%st(0)" : "=a"(sw) : : "st", "st(1)"); SAY("x87", "stack_top", "", sw >> 11 & 7);
  __asm__ volatile("fnclex\n fldz\n fld1\n fdivp\n fnstsw %0\n fstp %%st(0)\n fnclex" : "=a"(sw) : : "st", "st(1)"); SAY("x87", "zero_divide_flag", "", sw >> 2 & 1);
}

EXPORT void _start(void) {
  mxcsr(CSR); fcw(FCW);
  upper_halves(); lanes(); nan_operands(); nan_made(); nan_compares(); zeros(); rounding(); denormals(); x87();
}
