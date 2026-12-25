// mf2 (2026-12-06, from renut_nx_ultimate_base's rex/ppc/fma_single.h, its port 96 and M-24): the
// single-precision fused multiply-adds (fmadds, fmsubs, fnmadds, fnmsubs) rounded once, as the Xenon does, instead of
// twice.
//
// The Xenon computes a * b + c exactly and rounds the result once to single precision. The generated code computed it in
// double (std::fma: rounded to 53 bits) and then rounded that to single: a double rounding, which in rare cases (the
// double result exactly halfway between two floats while the exact one was not; for random inputs about one operation in
// a few hundred million) is one unit in the last place off the Xenon's. It also kept every single-precision chain in
// double registers: an fcvt before and two after each such operation.
//
// FmaddsSingle (tools/fma_single.py, inputs not proven): when all three inputs are exact floats, one single-precision
// fused multiply-add (fmaf: one `fmadd s` on the AArch64), the Xenon's result exactly; GCC folds the test away where it
// sees the inputs' origin. An input that is not a float keeps the double form, as before.
// The *Known forms (tools/single_floats.py: the three inputs proven single by its analysis of the guest code): only the
// single-precision operation. FnmaddsSingleKnown / FnmsubsSingleKnown: as rex/ppc/fpu_fma.h's fnmadd / fnmsub (the
// fused result kept in its register so GCC cannot fold the negation into FNMADD / FMSUB, which differ on the sign of
// zero; a NaN result not negated), in single precision.
// The scalar statements run with flush to zero off (the generator's disableFlushMode), so a single denormal input is
// used as it is in float as in double.
// REX_FMADDS_DOUBLE_ROUNDING (compile time): the double forms everywhere, as before.
#pragma once

#include <bit>
#include <cmath>
#include <cstdint>

namespace rex::ppc {

[[gnu::always_inline]] inline bool IsExactSingle(double x) {
  return std::bit_cast<uint64_t>(double(float(x))) == std::bit_cast<uint64_t>(x);
}

// The double form the generator wrote (two roundings).
[[gnu::always_inline]] inline double FmaddsDouble(double a, double b, double c) { return double(float(std::fma(a, b, c))); }

// a * b + c rounded once to single precision when a, b and c are floats; otherwise the double form.
[[gnu::always_inline]] inline double FmaddsSingle(double a, double b, double c) {
#if !defined(REX_FMADDS_DOUBLE_ROUNDING)
  if (__builtin_expect(IsExactSingle(a) & IsExactSingle(b) & IsExactSingle(c), 1))
    return double(std::fmaf(float(a), float(b), float(c)));
#endif
  return FmaddsDouble(a, b, c);
}

[[gnu::always_inline]] inline double FmaddsSingleKnown(double a, double b, double c) {
#if !defined(REX_FMADDS_DOUBLE_ROUNDING)
  return double(__builtin_fmaf(float(a), float(b), float(c)));
#else
  return double(float(__builtin_fma(a, b, c)));
#endif
}

namespace fma_single {
[[gnu::always_inline]] inline float keep(float t) {
#if defined(__aarch64__) || defined(_M_ARM64)
  __asm__("" : "+w"(t));
#elif defined(__x86_64__) || defined(__i386__)
  __asm__("" : "+x"(t));
#endif
  return t;
}
}  // namespace fma_single

// fnmadds: -(a * c + b) rounded once; a NaN result is not negated.
[[gnu::always_inline]] inline double FnmaddsSingleKnown(double a, double c, double b) {
  const float t = fma_single::keep(__builtin_fmaf(float(a), float(c), float(b)));
  return double(t != t ? t : -t);
}

// fnmsubs: -(a * c - b) rounded once; a NaN result is not negated.
[[gnu::always_inline]] inline double FnmsubsSingleKnown(double a, double c, double b) {
  const float t = fma_single::keep(__builtin_fmaf(float(a), float(c), -float(b)));
  return double(t != t ? t : -t);
}

}  // namespace rex::ppc
