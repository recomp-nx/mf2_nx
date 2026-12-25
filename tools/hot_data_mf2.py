#!/usr/bin/env python3
"""mf2_nx (2026-12-15): renut_nx_ultimate_base's tools/hot_data.py (its game-code idea 259) for this tree: the runtime's busy
variables from our own console profile (mf2_profiler.log), written as app/config/hot_data.txt for tools/hot_data_ld.py.

    python tools/hot_data_mf2.py --elf out/switch/mf2.elf --log <the console's mf2_profiler.log> [--log ...]
                                 [--block N ...] --out app/config/hot_data.txt

What differs from the base's: the samples are the profiler's 16-byte code lines ("+0x<offset> x<count>", offsets are the
ELF's addresses), the variables come from the ELF's symbol table (nm -S: address, size, the section it is in, so its own
input section is .data.<name> or .bss.<name>, -fdata-sections), and the code is disassembled with capstone, not objdump.
The rest is the base's: a variable is "near" a sample when a use of it is within --near instructions of a sampled line;
read-only variables go in [read], a variable written by one thread only in that thread's group, one written by several
threads (or atomic in several) stays where it is (false sharing), as do larger ones and constants.
"""
import argparse
import bisect
import collections
import re
import subprocess

import capstone

THREAD = re.compile(r'^  thread (.*?): \d+ samples while running')
LINE = re.compile(r'^\s+[\d.]+%\s+\+0x([0-9a-f]+) x(\d+)')


def samples(logs, blocks):
    out = collections.defaultdict(collections.Counter)
    for path in logs:
        parts = open(path, encoding='utf-8', errors='replace').read().split('[cpu profile]')[1:]
        for i, b in enumerate(parts, 1):
            if blocks and i not in blocks:
                continue
            cur = None
            for l in b.splitlines():
                m = THREAD.match(l)
                if m:
                    cur = m.group(1)
                    continue
                m = LINE.match(l)
                if m and cur:
                    base = int(m.group(1), 16)
                    for k in range(4):  # the line's four instructions
                        out[cur][base + 4 * k] += int(m.group(2))
    return out


def group_of(thread):
    return re.sub(r'(\s*\().*$', '', thread).strip() or '?'


def sections_of(elf):
    secs = {}
    for l in subprocess.run(['readelf', '-S', '-W', elf], capture_output=True, text=True).stdout.splitlines():
        m = re.match(r'\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)', l)
        if m:
            secs[m.group(1)] = (int(m.group(2), 16), int(m.group(3), 16), int(m.group(4), 16))
    return secs


def symbols(elf, secs):
    """(variables [(address, size, input section)], functions [(address, size, name)]) from nm -S."""
    V, F = [], []
    out = subprocess.run(['nm', '-S', '--defined-only', elf], capture_output=True, text=True, errors='replace').stdout
    def sec_of(a):
        for name in ('.data', '.bss', '.rodata'):
            s = secs.get(name)
            if s and s[0] <= a < s[0] + s[2]:
                return name
        return None
    for l in out.splitlines():
        q = l.split(None, 3)
        if len(q) != 4:
            continue
        a, n, t, name = int(q[0], 16), int(q[1], 16), q[2], q[3].strip()
        if name.startswith('$'):
            continue
        if t in 'tTwW':
            F.append((a, n, name))
        elif t in 'dDbBrRvV' and n:
            s = sec_of(a)
            if s:
                V.append((a, n, s + '.' + name))
    return sorted(V), sorted(F)


ADD = re.compile(r'^(x\d+), (x\d+), #(0x[0-9a-f]+|\d+)$')
MOV = re.compile(r'^(x\d+), (x\d+)$')
MEM = re.compile(r'\[(x\d+)(?:, #(-?(?:0x[0-9a-f]+|\d+)))?\](!)?')


def accesses(insns):
    reg, out = {}, []
    for i, (pc, mn, ops, adrp_page) in enumerate(insns):
        if mn == 'adrp':
            reg[ops.split(',')[0]] = (adrp_page, False)
            continue
        if mn == 'add':
            m = ADD.match(ops)
            if m and m.group(2) in reg:
                reg[m.group(1)] = (reg[m.group(2)][0] + int(m.group(3), 0), True)
                continue
        if mn == 'mov':
            m = MOV.match(ops)
            if m and m.group(2) in reg:
                reg[m.group(1)] = reg[m.group(2)]
                continue
        if mn in ('bl', 'blr'):
            for k in [k for k in reg if int(k[1:]) < 19]:
                if k in ('x0', 'x1', 'x2', 'x3', 'x4', 'x5') and reg[k][1]:
                    out.append((i, reg[k][0], 'p'))
                reg.pop(k)
            continue
        m = MEM.search(ops)
        if m and m.group(1) in reg:
            a = reg[m.group(1)][0] + int(m.group(2) or '0', 0)
            if re.match(r'(ldax?r|stlx?r|ldar|stxr|ldxr|stlr|ldadd|ldset|ldclr|swp|cas)', mn):
                out.append((i, a, 'a'))
            elif mn.startswith('st'):
                out.append((i, a, 'w'))
            elif mn.startswith('ld'):
                out.append((i, a, 'r'))
        d = re.match(r'([wx])(\d+)', ops)
        if d and not mn.startswith(('st', 'cmp', 'cmn', 'tst', 'prf', 'b.', 'cb', 'tb', 'ccm', 'fc')):
            reg.pop('x' + d.group(2), None)
            if mn == 'ldp':
                e = re.match(r'[wx]\d+, [wx](\d+)', ops)
                if e:
                    reg.pop('x' + e.group(1), None)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--elf', required=True)
    ap.add_argument('--log', action='append', default=[])
    ap.add_argument('--block', type=int, action='append', default=[])
    ap.add_argument('--out')
    ap.add_argument('--largest', type=int, default=256)
    ap.add_argument('--near', type=int, default=12)
    ap.add_argument('--least', type=int, default=1)
    a = ap.parse_args()
    S = samples(a.log, set(a.block))
    secs = sections_of(a.elf)
    V, F = symbols(a.elf, secs)
    vs, fs = [v[0] for v in V], [f[0] for f in F]
    text_addr, text_off, _ = secs['.text']
    elf = open(a.elf, 'rb')
    md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
    pcs = collections.defaultdict(collections.Counter)
    for t, c in S.items():
        pcs[group_of(t)].update(c)
    used = set()
    for c in pcs.values():
        for p in c:
            k = bisect.bisect_right(fs, p) - 1
            if k >= 0 and p < F[k][0] + max(F[k][1], 4):
                used.add(k)
    heat = collections.defaultdict(collections.Counter)
    how = collections.defaultdict(lambda: collections.defaultdict(set))
    for k in used:
        start, size = F[k][0], max(F[k][1], 4)
        if size > 1 << 20:
            continue
        elf.seek(text_off + start - text_addr)
        raw = elf.read(size)
        insns = []
        for ins in md.disasm(raw, start):
            page = None
            if ins.mnemonic == 'adrp':
                mm = re.search(r'#(0x[0-9a-f]+)', ins.op_str)
                page = int(mm.group(1), 16) if mm else None
                if page is None:
                    continue
            insns.append((ins.address, ins.mnemonic, ins.op_str, page))
        use = accesses(insns)
        if not use:
            continue
        runs = {g: [c.get(x[0], 0) for x in insns] for g, c in pcs.items()}
        runs = {g: w for g, w in runs.items() if any(w)}
        for i, addr, kind in use:
            v = bisect.bisect_right(vs, addr) - 1
            if v < 0 or addr >= V[v][0] + V[v][1]:
                continue
            for g, w in runs.items():
                n = sum(w[max(0, i - a.near):i + a.near + 1])
                if n:
                    heat[v][g] += n
                if n or kind in 'wa':
                    how[v][g].add(kind)
    groups, left = collections.defaultdict(list), collections.Counter()
    for v, h in heat.items():
        addr, size, name = V[v]
        n = sum(h.values())
        if n < a.least:
            continue
        kinds = set().union(*how[v].values())
        if name.startswith('.rodata'):
            left['constants'] += 1
            continue
        if size > a.largest:
            left['larger than %d' % a.largest] += 1
            continue
        if 'a' in kinds and len(how[v]) > 1:
            left['atomic, several threads'] += 1
            continue
        if 'w' in kinds or 'a' in kinds or 'p' in kinds:
            if len(how[v]) > 1:
                left['written, several threads'] += 1
                continue
            groups[next(iter(how[v]))].append((n, size, name))
        else:
            groups['read'].append((n, size, name))
    lines = {V[v][0] // 64 for v in heat}
    print('hot_data_mf2: %d variables near samples on %d cache lines; left out: %s' % (
        len(heat), len(lines), ', '.join('%s %d' % x for x in left.most_common())))
    text = ['# The runtime\'s busy variables by who uses them (tools/hot_data_mf2.py from our console profile; idea 259 of',
            '# renut_nx_ultimate_base): the linker script puts each group together (tools/hot_data_ld.py). Names a build does',
            '# not have are ignored.']
    for g in sorted(groups, key=lambda g: (g != 'read', g)):
        rows = sorted(set(groups[g]), key=lambda r: (-r[0], r[2]))
        names = {r[2] for r in rows}
        now = {V[v][0] // 64 for v in heat if V[v][2] in names}
        total = sum(r[1] for r in rows)
        print('  %-18s %4d variables, %6d bytes: %4d cache lines now, about %d together' % (g, len(rows), total, len(now), total // 64 + 1))
        text.append('[%s]' % re.sub(r'[^A-Za-z0-9 _#@.-]', '_', g))
        seen = set()
        for n, size, name in rows:
            if name not in seen:
                seen.add(name)
                text.append('%s %d %d' % (name, size, n))
    if a.out:
        with open(a.out, 'w', encoding='utf-8', newline='\n') as f:
            f.write('\n'.join(text) + '\n')


if __name__ == '__main__':
    main()
