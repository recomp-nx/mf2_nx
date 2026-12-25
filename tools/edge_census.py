#!/usr/bin/env python3
"""mf2 (2026-12-12): the direct-call edge census (diagnostic), the input for inlining hot call chains.

Every direct call statement of the generated code (`__imp__sub_X(ctx, base);` or `sub_X(ctx, base);` on a line of its
own) gets a site number:
    REX_EDGE(<n>) __imp__sub_X(ctx, base);
REX_EDGE is empty unless the build has REX_EDGE_CENSUS_ON (app/CMakeLists.txt: the file app/edge_census_on.txt
exists); then it counts the call, apart for the main thread's context (core 0) and every other thread's
(src/cpu/mf2_edge_census.cpp writes the counts). The site list (number, caller, callee) is written to
<gen>/edge_sites.txt. Calls already inlined (REX_INL), promoted indirect calls and the constant-size memcpy / memset
forms are not counted.

Tagging happens only while app/edge_census_on.txt exists; without it the tree is left untagged (a census build and a
normal one differ only in these tags). --restore removes every tag (run first: the other passes read calls by their
plain form). Idempotent.

mf2_nx (2026-12-13): every module's tree is tagged (the boot module and the two DLLs), each in its own range of site
numbers: --slice N (the module's place in app/mf2_manifest.toml: 0 the entry point, 1.. its [[modules]]) numbers its
sites from N * SLICE; the census's counters (src/cpu/mf2_edge_census.cpp, MAX_SITES) are shared by all of them.

usage: edge_census.py --gen <app/generated/default> [--slice N] [--restore]
"""
import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ON_FILE = os.path.join(ROOT, 'app', 'edge_census_on.txt')
FUNC_RE = re.compile(r'^DEFINE_REX_FUNC\((sub_[0-9A-F]{8})\) \{$')
CALL_RE = re.compile(r'^(\t+)((?:__imp__)?(sub_[0-9A-F]{8}))\(ctx, base\);$')
TAG_RE = re.compile(r'REX_EDGE\(\d+\) ')
BEGIN = '// mf2: edge census (tools/edge_census.py)'
END = '// mf2: end of the edge census (tools/edge_census.py)'
PCH_MACRO = BEGIN + '''
#ifndef REX_EDGE
#if defined(REX_EDGE_CENSUS_ON)
extern "C" {
extern const void *g_rex_edge_main_ctx;
extern unsigned g_rex_edge_main[];
extern unsigned g_rex_edge_other[];
}
#define REX_EDGE(n) ((static_cast<const void *>(&ctx) == g_rex_edge_main_ctx ? g_rex_edge_main : g_rex_edge_other)[n]++),
#else
#define REX_EDGE(n)
#endif
#endif
''' + END + '\n'
MAX_SITES = 1 << 20
SLICE = 1 << 18  # mf2_nx: the sites of one module (Mafia2_ReleaseDLL: about 223 000), four modules at most


def files(gen):
    return sorted(f for f in os.listdir(gen) if f.endswith('.cpp'))


def pch_path(gen):
    pchs = [f for f in os.listdir(gen) if f.endswith('_pch.h')]
    return os.path.join(gen, pchs[0]) if pchs else None


def restore(gen):
    n = 0
    for f in files(gen):
        p = os.path.join(gen, f)
        text = open(p, encoding='utf-8').read()
        if 'REX_EDGE(' not in text:
            continue
        new = TAG_RE.sub('', text)
        if new != text:
            n += 1
            open(p, 'w', encoding='utf-8', newline='\n').write(new)
    pch = pch_path(gen)
    if pch:
        text = open(pch, encoding='utf-8').read()
        if BEGIN in text:
            a = text.index(BEGIN)
            if a and text[a - 1] == '\n':
                a -= 1  # the empty line the insertion added before the block
            b = text.index(END) + len(END) + 1
            open(pch, 'w', encoding='utf-8', newline='\n').write(text[:a] + text[b:])
    print('edge_census: tags removed from %d files' % n)


def tag(gen, first=0):
    sites = []
    for f in files(gen):
        p = os.path.join(gen, f)
        lines = open(p, encoding='utf-8').read().split('\n')
        caller = None
        changed = False
        for i, l in enumerate(lines):
            m = FUNC_RE.match(l)
            if m:
                caller = m.group(1)
                continue
            if l.startswith('static inline void inl_'):
                caller = None  # an inline leaf copy (calls nothing)
                continue
            m = CALL_RE.match(l)
            if not m or caller is None:
                continue
            n = first + len(sites)
            sites.append((n, caller[4:], m.group(3)[4:], f))
            lines[i] = '%sREX_EDGE(%d) %s(ctx, base);' % (m.group(1), n, m.group(2))
            changed = True
        if changed:
            open(p, 'w', encoding='utf-8', newline='\n').write('\n'.join(lines))
    if len(sites) > SLICE or first + len(sites) > MAX_SITES:
        sys.exit("edge_census: %d sites from %d, more than a module's range (%d) or the census (%d) holds" %
                 (len(sites), first, SLICE, MAX_SITES))
    pch = pch_path(gen)
    text = open(pch, encoding='utf-8').read()
    if BEGIN not in text:
        # before the first DECLARE / definition the generated files use: at the end of the pch
        open(pch, 'w', encoding='utf-8', newline='\n').write(text + '\n' + PCH_MACRO)
    with open(os.path.join(gen, 'edge_sites.txt'), 'w', encoding='utf-8', newline='\n') as out:
        out.write('# site caller callee file (tools/edge_census.py)\n')
        for s in sites:
            out.write('%d %s %s %s\n' % s)
    print('edge_census: %d call sites tagged' % len(sites))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--gen', required=True)
    ap.add_argument('--restore', action='store_true')
    ap.add_argument('--slice', type=int, default=0, help="the module's range of site numbers (mf2_nx)")
    a = ap.parse_args()
    if a.restore:
        restore(a.gen)
        return
    if not os.path.isfile(ON_FILE):
        print('edge_census: off (no %s): nothing tagged' % ON_FILE)
        return
    restore(a.gen)
    tag(a.gen, a.slice * SLICE)


if __name__ == '__main__':
    main()
