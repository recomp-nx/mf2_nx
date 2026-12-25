#!/usr/bin/env python3
"""mf2 (2026-12-06, from renut_nx_ultimate_base's port 469; upstream ReXGlue SDK v0.12's 55dd9b0b56): guest
calls in tail position as guaranteed tail calls.

A call of a guest function or kernel export with (ctx, base) that is the last thing a function does
(`sub_X(ctx, base);` right before `return;`, from a PowerPC branch to a function) becomes
`REX_MUSTTAIL return sub_X(ctx, base);` (rex/ppc/func.h: [[gnu::musttail]] with GCC 15 or later, [[clang::musttail]]).
Chains of such branches then run in constant host stack, each a jump. The same meaning in C++; GCC did it at -O2
where it could, now it must. Only:
  - in functions of the standard signature (DEFINE_REX_FUNC and inline_leaves.py's inl_ copies): a tail call needs
    the caller's and the callee's to match;
  - not REX_INL(...) (inline_leaves.py's inlinable leaf calls: a tail call would keep GCC from inlining them), not
    indirect calls, not setjmp / longjmp.
The last post-codegen step, and --restore the first (the other steps, e.g. direct_calls.py --redo, see only the
generator's form). MF2_GEN_TAIL_CALLS=0 in the environment: none. -DREX_MUSTTAIL_OFF: plain returns of the
call.
  python tools/tail_calls.py --gen app/generated/default [--check] [--restore]
"""
import argparse
import glob
import os
import re
import sys

STANDARD = re.compile(r'^(?:DEFINE_REX_FUNC\(\w+\)|static inline void inl_sub_[0-9A-F]+\(PPCContext& __restrict ctx, '
                      r'uint8_t\* base\))\s*\{\s*$')
OTHER_HEADER = re.compile(r'^[A-Za-z_][^;]*\)\s*(?:const\s*)?\{\s*$')
CALL = re.compile(r'^(\t+)((?:__imp__)?sub_[0-9A-F]+|__imp__[A-Za-z_][A-Za-z0-9_]*)\(ctx, base\);$')
TAIL = re.compile(r'^(\t+)REX_MUSTTAIL return ((?:__imp__)?sub_[0-9A-F]+|__imp__[A-Za-z_][A-Za-z0-9_]*)\(ctx, base\);$',
                  re.M)
EXCLUDE = re.compile(r'setjmp|longjmp')


def rewrite(text):
    lines = text.split('\n')
    out = []
    eligible = False
    n = 0
    i = 0
    while i < len(lines):
        line = lines[i]
        if STANDARD.match(line):
            eligible = True
        elif line.startswith('}'):
            eligible = False
        elif OTHER_HEADER.match(line) and not line.startswith(('loc_', '#', '//')):
            eligible = False
        m = CALL.match(line) if eligible else None
        if m and i + 1 < len(lines) and lines[i + 1] == m.group(1) + 'return;' and not EXCLUDE.search(m.group(2)):
            out.append(f'{m.group(1)}REX_MUSTTAIL return {m.group(2)}(ctx, base);')
            n += 1
            i += 2
            continue
        out.append(line)
        i += 1
    return '\n'.join(out), n


def restore(text):
    return TAIL.subn(lambda m: f'{m.group(1)}{m.group(2)}(ctx, base);\n{m.group(1)}return;', text)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--gen', required=True)
    ap.add_argument('--check', action='store_true', help='count only, write nothing')
    ap.add_argument('--restore', action='store_true', help="the generator's form back (call; return;)")
    a = ap.parse_args()
    off = os.environ.get('MF2_GEN_TAIL_CALLS') == '0'
    total = files = 0
    for path in sorted(glob.glob(os.path.join(a.gen, '*_recomp[._]*.cpp'))):
        raw = open(path, 'rb').read()
        crlf = b'\r\n' in raw
        text = raw.decode('utf-8').replace('\r\n', '\n')
        new, n = restore(text) if (a.restore or off) else rewrite(text)
        if n:
            total += n
            files += 1
            if not a.check:
                open(path, 'wb').write((new.replace('\n', '\r\n') if crlf else new).encode('utf-8'))
    if a.restore or off:
        print(f'tail_calls --restore: {total} guaranteed tail calls back to call; return; in {files} files'
              + (' (MF2_GEN_TAIL_CALLS=0)' if off and not a.restore else ''))
    else:
        print(f'tail_calls: {total} calls in tail position made guaranteed tail calls in {files} files'
              + (' (check only)' if a.check else ''))
    return 0


if __name__ == '__main__':
    sys.exit(main())
