# VMX / FPU accuracy on AArch64: status and open items

Last updated 2026-10-23 (mf2 v131).

## Done in v131 (AArch64 path only unless noted)

| Instruction | Change | Where | Verified against |
|---|---|---|---|
| vmaxfp / vminfp | NEON FMAX/FMIN: NaN propagates, max(+0,-0) = +0 | `include/rex/ppc/vmx_fp.h` | QEMU AltiVec; Xenia hardware results (2600 each, 10 remaining = open item 1) |
| vmaddfp / vnmsubfp (+128 forms) | Fused (one rounding); vnmsubfp keeps NaN sign | `vmx_fp.h` | QEMU; Xenia hardware results (62400 each, 1842 remaining = open item 1) |
| vrefp / vrsqrtefp / vexptefp / vlogefp | Hardware table estimates (own code, hardware constants) | `vmx_fp.h`, `tests/vmx_estimates_test.cpp` | Xenia hardware results 104/104 each; 70M-input cross-check |
| fres / frsqrte | Hardware table estimates; frsqrte normalizes denormals, passes NaN | `include/rex/ppc/fpu_est.h`, `tests/fpu_estimates_test.cpp` | Xenia hardware results 12/12 each (only 2-3 table entries covered) |
| fctid / fctidz / fctiw | `fcti_inline = true` in the project's manifest (simde rounds halves away from zero on ARM) | `app/mf2_manifest.toml`, `diet_ops.h` | qemu-ppc fctiw |
| vcmpbfp | NaN sets both bits (0xC0000000) | `vmx_fp.h` | QEMU; Xenia hardware results 2600/2600 |
| vmsum3fp128 / vmsum4fp128 | rexglue-sdk PR #492 applied verbatim (overflow of finite sum -> QNaN) - all hosts | `src/codegen/builders/vector.cpp` | PR's own tests |

Result: the disappearing character (NaN scene AABB from vminfp/vmaxfp dropping NaN) is fixed without workarounds;
5/5 runs clean, no performance change noticed.

Hardware reference data: Xenia `src/xenia/cpu/ppc/testing/instr__gen_*.s` (xenia-canary `arm64` branch). Provenance
of the hardware not confirmed, but its estimate results match the Cell PPE tables bit for bit (so a PPE-family chip).
Harness: `/home/claude/vmxdiff/hw` (gen.py -> hw_cases.h, arm_hw.cpp).

## Open items (not done)

1. **NaN operand order when 2+ inputs are NaN** (vmaxfp, vminfp, vmaddfp, vnmsubfp, vaddfp, vsubfp).
   Hardware returns the first NaN by operand order (vA, then vB, then vC; for vmaddfp vB is the addend), unchanged
   even if a later one is signaling. AArch64 prefers a signaling NaN and quiets it. Only the NaN bit pattern differs.
   Fix: per-lane select on the inputs' NaN masks after the NEON op.
2. **vpkd3d128 / vupkd3d128 NORMPACKED64 (4:20:20:20)** in `src/codegen/builders/vector.cpp` looks broken:
   unpack does `int32_t(u64 << 44) >> 44` (truncates to the low 32 bits, which are 0, so x is always 0), similar for
   y; pack/unpack don't handle the host lane reversal; pack doesn't use the 3.0+X form. Not used by the game. Compare
   with Xenia's PACK/UNPACK (ULONG_4202020) before fixing.
3. **Upstream report** (`/mnt/user-data/outputs/vmx_inf_box_repro.c` and the earlier write-up) still describes the
   rejected 0 x INF theory. Rewrite with the verified cause: simde_mm_min_ps/max_ps use x86 NaN semantics on every
   host; PowerPC returns NaN.
4. Not verifiable without hardware: VMX128-only vpkd3d128/vupkd3d128 other formats, vmsum summation order /
   infinite-input behaviour (PR #492 and xenia-canary's a64 backend disagree).
5. Minor, all hosts: scalar fnmadd/fnmadds/fnmsubs flip NaN sign; GCC turns `-std::fma(a,b,c)` into AArch64 FNMADD,
   which gives +0 where PowerPC gives -0 for exact-zero results.
