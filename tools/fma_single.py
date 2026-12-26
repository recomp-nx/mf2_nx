#!/usr/bin/env python3
"""mf2 (2026-12-06, from renut_nx_ultimate_base's tools/fma_single.py, its port 96): the single-precision fused
multiply-adds rounded once, as the Xenon rounds them.

The generator writes fmadds / fmsubs as
    X.f64 = double(float(std::fma(A.f64, B.f64, C.f64)));        (fmsubs: -C.f64)
a double fused multiply-add rounded again to single: two roundings, where the Xenon rounds the exact result once. This
step writes them as
    X.f64 = REX_FMADDS(A.f64, B.f64, C.f64);
with REX_FMADDS = rex::ppc::FmaddsSingle (sdk/include/rex/ppc/fma_single.h): one single-precision fused multiply-add
when the three inputs are floats (the Xenon's result exactly), the double form otherwise. tools/single_floats.py runs
first and writes REX_FMADDS_KNOWN (no test) where its analysis proves the three inputs single; this step takes the
rest. fnmadds / fnmsubs are rex::ppc::fnmadd / fnmsub here (rex/ppc/fpu_fma.h) and are not this step's form (only
single_floats.py's proven ones change). The two roundings differ in rare cases (about one operation in a few hundred
million for random inputs, by one unit in the last place). REX_FMADDS_DOUBLE_ROUNDING gives the double forms back;
MF2_FMA_SINGLE_OFF=1 (environment, at the post-codegen run) skips the step.

The statements stay where they are (the flush mode at each is the generator's: the scalar FPU's, no flush). Idempotent.
  python tools/fma_single.py --gen app/generated/default [--check]
"""
import argparse
import glob
import os
import re
import sys

OPERAND = r'(-?[A-Za-z_][\w.]*)'
FORM = re.compile(r'double\(float\((-?)std::fma\(' + OPERAND + r', ' + OPERAND + r', ' + OPERAND + r'\)\)\)')

MARKER = '// rexglue ports: the single-precision fused multiply-adds rounded once (tools/fma_single.py)'
MACROS = MARKER + '''
#ifndef REX_FMADDS
#include <rex/ppc/fma_single.h>
#define REX_FMADDS(a, b, c) rex::ppc::FmaddsSingle((a), (b), (c))
#endif  // REX_FMADDS
// (end of the macros of tools/fma_single.py)
'''


def rewrite(text):
    count = [0]

    def repl(m):
        count[0] += 1
        call = 'REX_FMADDS(%s, %s, %s)' % (m.group(2), m.group(3), m.group(4))
        return '(-%s)' % call if m.group(1) else call

    return FORM.sub(repl, text), count[0]


UNDO = re.compile(r'(\(-)?REX_FMADDS\(' + OPERAND + r', ' + OPERAND + r', ' + OPERAND + r'\)(\))?')


def restore(text):
    """REX_FMADDS back to the generator's form (--restore)."""
    count = [0]

    def repl(m):
        if bool(m.group(1)) != bool(m.group(5)):
            return m.group(0)
        count[0] += 1
        return 'double(float(%sstd::fma(%s, %s, %s)))' % ('-' if m.group(1) else '', m.group(2), m.group(3), m.group(4))

    return UNDO.sub(repl, text), count[0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', required=True, help='generated folder (*_recomp.N.cpp and *_pch.h)')
    ap.add_argument('--check', action='store_true', help='count only, write nothing')
    ap.add_argument('--restore', action='store_true', help="REX_FMADDS back to the generator's form (the pass off)")
    a = ap.parse_args()
    if os.environ.get('MF2_FMA_SINGLE_OFF'):
        print('fma_single: off (MF2_FMA_SINGLE_OFF)')
        return 0
    total = files = 0
    for path in sorted(glob.glob(os.path.join(a.gen, '*_recomp[._]*.cpp'))):
        text = open(path, encoding='utf-8').read()
        new, n = (restore if a.restore else rewrite)(text)
        if n:
            total += n
            files += 1
            if not a.check:
                open(path, 'w', encoding='utf-8', newline='\n').write(new)
    # mf2_nx (2026-12-13): the macros go into the pch in --restore mode too (see tools/single_floats.py).
    if not a.check:
        pchs = glob.glob(os.path.join(a.gen, '*_pch.h'))
        if len(pchs) != 1:
            sys.exit('ERROR (post-codegen patch): fma_single: no single *_pch.h in %s' % a.gen)
        text = open(pchs[0], encoding='utf-8').read()
        if MARKER not in text:
            anchor = '#define REX_LOAD_U8(x)'
            if anchor not in text:
                sys.exit('ERROR (post-codegen patch): fma_single: no REX_LOAD_U8 in %s' % pchs[0])
            text = text.replace(anchor, MACROS + anchor, 1)
            open(pchs[0], 'w', encoding='utf-8', newline='\n').write(text)
    if a.restore:
        print('fma_single --restore: %d REX_FMADDS back to the double form (%d files)' % (total, files))
        return 0
    print('fma_single%s: %d single-precision fused multiply-adds rounded once (%d files)' % (
        ' (check only)' if a.check else '', total, files))
    return 0


if __name__ == '__main__':
    sys.exit(main())
