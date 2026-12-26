#!/usr/bin/env python3
# mf2_nx (2026-12-17): copies of recompiled functions that compute in double precision.
#
# A PowerPC single-precision instruction (fadds, fmuls, fmadds, ...) rounds its result to a float. The recompiled code
# holds every FP register as a double, so each such instruction is `double(float(EXPR))`: the operation, a conversion
# to float and one back (two fcvt on AArch64 per instruction). In the audio mixer's filter loops that is a large share
# of the instructions (tools/profile_fcvt).
#
# This tool takes a function's body out of the generated code as built (after the post-codegen passes) and removes
# those round trips: a value is a double from its load (lfs) to its store (stfs), where it is rounded to a float once.
# The copy differs from the original only in the last bits of the floats it stores: the integers, the branches, the
# calls, the order of the loads and stores and the store cards are the same text. It refuses a function where that
# would not hold:
#   - a conversion to an integer (fctiw, fctiwz, fctid, fctidz), frsp, fsel, stfiwx, a read or write of FPSCR;
#   - a store of a computed register's 64 bits (stfd) anywhere but a spill slot of the function's own frame that is
#     read back with lfd only (the compiler's spills: the same 64 bits come back), and not across a call;
#   - an FP compare with an operand that comes from arithmetic (the branch could go the other way). Found by a
#     dataflow over the function's blocks: a register is "plain" after a load, a constant or a sign change of a plain
#     one, "computed" after arithmetic, and at a label the worst of the ways in.
#   - a call with a computed value in an FP register the callee reads before it writes it (the callee's arguments;
#     by the callee's text in order, and every f1-f13 it has not written at its own first call).
#
# Output: an .inc of static functions fpd_sub_X, and static inline copies of the register save/restore helpers they
# call (each module's objects have their own, with local names), for app/src/cpu/mf2_fmod_doubles.cpp to hook.
# The copies call their callees as the generated code did when the copy was made (__imp__sub_X, the recompiled one):
# tools/post_codegen_switch.py runs the tool after its passes, so the copies are always the built code's.
#
# Usage: python3 tools/fp_doubles.py [--gen <generated folder>] [--out <file>] [--check] sub_X [sub_Y ...]
#   --check: write nothing, exit 1 if <file> is not what the tool would write now.
#   --cut <folder>: only write each named function's generated body, unchanged, as <folder>/mx_<name>.cpp (what
#     tools/fp_doubles_test and tools/native_collide_test compile as "the generated function").
import hashlib
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEN = os.path.join(ROOT, 'app', 'generated', 'release')
OUT = os.path.join(GEN, 'mf2_fmod_doubles_bodies.inc')

REFUSED = {'fctiw', 'fctiwz', 'fctid', 'fctidz', 'frsp', 'fsel', 'stfiwx', 'mffs', 'mtfsf', 'mtfsfi', 'mtfsb0',
           'mtfsb1', 'mcrfs'}
HELPER = re.compile(r'(?<![\w])__(save|rest)(gprlr|fpr)_(\d+)\(ctx, base\)')
KEY = 'double(float('


def drop_round_trips(text):
    """double(float(EXPR)) -> (EXPR), by matching brackets. Returns the text and the count."""
    out = []
    count = 0
    i = 0
    while True:
        j = text.find(KEY, i)
        if j < 0:
            out.append(text[i:])
            return ''.join(out), count
        out.append(text[i:j])
        k = j + len(KEY)
        start = k
        depth = 1
        while depth:
            c = text[k]
            if c == '(':
                depth += 1
            elif c == ')':
                depth -= 1
            elif c in ';\n':
                sys.exit('fp_doubles: unbalanced brackets after ' + text[j:j + 60])
            k += 1
        inner, more = drop_round_trips(text[start:k - 1])
        if text[k] != ')':
            sys.exit('fp_doubles: float( does not end its double( at ' + text[j:j + 80])
        if re.fullmatch(r'\s*(ctx\.|ll_)f\d+\.f64\s*', inner):
            sys.exit('fp_doubles: a bare register rounded to float (frsp): ' + text[j:k + 1])
        out.append('(' + inner + ')')
        count += 1 + more
        i = k + 1


def reg(token):
    return re.sub(r'^(ctx\.|ll_)', '', token)


FREG = r'((?:ctx\.|ll_)f\d+)'
A_PLAIN = re.compile(r'^\t' + FREG + r'\.(?:f64|u64) = (?:double\(REX_LOAD_F32\(|double\(REX_RO_CFG_F32\(|REX_LOAD_U64\(|'
                     r'REX_LOAD_F64\(|REX_RO_CFG_U64\()')
A_COPY = re.compile(r'^\t' + FREG + r'\.(?:f64|u64) = ' + FREG + r'\.(?:f64|u64)'
                    r'(?: [&^|] ~?0x8000000000000000)?;$')
A_ANY = re.compile(r'^\t' + FREG + r'\.(?:f64|u64|s64|f32|u32) = ')
COMPARE = re.compile(r'\.compare\(' + FREG + r'\.f64, ' + FREG + r'\.f64\)')
LOOP_COPY = re.compile(r'^\tREX_LOOP_(?:IN|OUT)\(ll_f\d+, ctx\.f\d+\);$')
R1 = r'(?:ctx\.|ll_)r1\.u32 \+ (-?\d+)'
SPILL = re.compile(r'^\tREX_STORE_U64\(' + R1 + r', ' + FREG + r'\.u64\);$')        # stfd fN,d(r1)
UNSPILL = re.compile(r'^\t' + FREG + r'\.u64 = REX_LOAD_U64\(' + R1 + r'\);$')      # lfd fN,d(r1)
STORE64 = re.compile(r'REX_STORE_U64\w*\(.*' + FREG + r'\.u64\);$')                # any other stfd
FRAME_STORE = re.compile(r'REX_STORE_U(8|16|32|64)\w*\((?:\d+, )?' + R1 + r',')
FRAME_LOAD = re.compile(r'REX_LOAD_[UF](8|16|32|64)\(' + R1 + r'\)')
R1_SET = re.compile(r'^\t(?:ctx\.|ll_)r1\.(?:u32|s64|u64|s32) = ')
CALL = re.compile(r'^\t((?:__imp__)?(?:sub_[0-9A-F]{8}|__\w+))\(ctx, base\);$')
LABEL = re.compile(r'^(loc_[0-9A-F]+):$')
GOTO = re.compile(r'goto (loc_[0-9A-F]+);')


def reads_first(text):
    """The FP registers a callee reads before it writes them, by its text in order (its FP arguments)."""
    written, read = set(), set()
    for l in text.split('\n')[1:]:
        s = l.strip()
        if s.startswith('//') or s.startswith(('REX_LEAF_LOCAL', 'REX_LOOP_LOCAL', 'REX_LOOP_IN', 'REX_LOOP_OUT')):
            continue
        if re.search(r'\(ctx, base\);$', s) and not HELPER.search(l):
            read |= {'f%d' % k for k in range(1, 14)} - written  # handed on to its own callee, for all we know
            break
        target = re.match(r'(?:ctx\.|l_|ll_)(f\d+)\.(?:f64|u64) = ', s)
        for m in re.finditer(r'(?:ctx\.|l_|ll_)(f\d+)\.(?:f64|u64|f32|u32|s64)', s[target.end():] if target else s):
            if m.group(1) not in written:
                read.add(m.group(1))
        if target:
            written.add(target.group(1))
    return read


def dataflow(name, lines, body_of):
    """The compares' operands and the FP registers at calls: plain or computed. Returns the report lines."""
    code = [l for l in lines if not l.lstrip().startswith('//')]
    # blocks: a list of [label, statements]
    blocks = [[None, []]]
    for l in code:
        m = LABEL.match(l)
        if m:
            blocks.append([m.group(1), []])
        else:
            blocks[-1][1].append(l)
    index = {b[0]: n for n, b in enumerate(blocks) if b[0]}
    succ = []
    for n, (label, body) in enumerate(blocks):
        s = set()
        for l in body:
            for t in GOTO.findall(l):
                if t not in index:
                    sys.exit('fp_doubles: %s: goto to an unknown label %s' % (name, t))
                s.add(index[t])
        last = next((l.strip() for l in reversed(body) if l.strip()), '')
        if n + 1 < len(blocks) and not (last == 'return;' or re.fullmatch(r'goto loc_[0-9A-F]+;', last)):
            s.add(n + 1)
        succ.append(s)

    def slots_over(state, at, size):
        return [x for x in state if x.startswith('slot') and at < int(x[4:]) + 8 and int(x[4:]) < at + size]

    def run(state, body, notes):
        state = set(state)  # the computed registers (fN) and spill slots (slotN: 8 bytes at N(r1))
        for l in body:
            m = COMPARE.search(l)
            if m and notes is not None:
                for t in m.groups():
                    notes.append(('compare', reg(t), reg(t) in state, l.strip()))
            m = CALL.match(l)
            if m:
                helper = bool(HELPER.search(l))
                if notes is not None:
                    notes.append(('call', m.group(1), sorted((r for r in state if r[0] == 'f' and 1 <= int(r[1:]) <= 13),
                                                             key=lambda r: int(r[1:])), l.strip()))
                    if not helper and any(x.startswith('slot') for x in state):
                        notes.append(('refuse', 'a computed value is in a spill slot across a call', l.strip()))
                if not helper:
                    state -= {'f%d' % k for k in range(0, 14)}  # the callee's own values, floats as before
                continue
            if LOOP_COPY.match(l):
                continue  # the loop's local and the register: one variable here
            if R1_SET.match(l):
                state -= {x for x in state if x.startswith('slot')}  # another frame from here on
                continue
            m = SPILL.match(l)
            if m:
                slot = 'slot%d' % int(m.group(1))
                state -= set(slots_over(state, int(m.group(1)), 8))
                if reg(m.group(2)) in state:
                    state.add(slot)
                continue
            m = UNSPILL.match(l)
            if m:
                at = int(m.group(2))
                over = slots_over(state, at, 8)
                if over and over != ['slot%d' % at] and notes is not None:
                    notes.append(('refuse', 'lfd over part of a spill slot', l.strip()))
                if over:
                    state.add(reg(m.group(1)))
                else:
                    state.discard(reg(m.group(1)))
                continue
            m = STORE64.search(l)
            if m:
                if reg(m.group(1)) in state and notes is not None:
                    notes.append(('refuse', "a computed register's 64 bits stored outside the frame's spill slots",
                                  l.strip()))
                continue
            m = FRAME_STORE.search(l)
            if m:
                state -= set(slots_over(state, int(m.group(2)), int(m.group(1)) // 8))
            m = FRAME_LOAD.search(l)
            if m and slots_over(state, int(m.group(2)), int(m.group(1)) // 8) and notes is not None:
                notes.append(('refuse', 'a spill slot with a computed value read another way', l.strip()))
            m = A_PLAIN.match(l)
            if m:
                state.discard(reg(m.group(1)))
                continue
            m = A_COPY.match(l)
            if m:
                if reg(m.group(2)) in state:
                    state.add(reg(m.group(1)))
                else:
                    state.discard(reg(m.group(1)))
                continue
            m = A_ANY.match(l)
            if m:
                state.add(reg(m.group(1)))
        return state

    entry = [None] * len(blocks)
    entry[0] = set()
    work = [0]
    while work:
        n = work.pop()
        out = run(entry[n], blocks[n][1], None)
        for s in succ[n]:
            if entry[s] is None or not out <= entry[s]:
                entry[s] = (entry[s] or set()) | out
                work.append(s)
    notes = []
    for n, (label, body) in enumerate(blocks):
        if entry[n] is not None:
            run(entry[n], body, notes)
    refused = [x for x in notes if x[0] == 'refuse']
    if refused:
        sys.exit('fp_doubles: %s: %s' % (name, '; '.join(sorted({'%s (%s)' % (x[1], x[2]) for x in refused}))))
    bad = [x for x in notes if x[0] == 'compare' and x[2]]
    if bad:
        sys.exit('fp_doubles: %s compares a computed value (the branch could change):\n  %s'
                 % (name, '\n  '.join(sorted({x[3] for x in bad}))))
    compares = len([x for x in notes if x[0] == 'compare']) // 2
    report = ['%d FP compares, every operand a loaded value' % compares]
    calls = {}
    for x in notes:
        if x[0] == 'call' and not HELPER.search(x[3]):
            calls.setdefault(x[1], set()).update(x[2])
    for callee in sorted(calls):
        takes = reads_first(body_of(callee.replace('__imp__', ''))[1])
        both = sorted(calls[callee] & takes, key=lambda r: int(r[1:]))
        if both:
            sys.exit('fp_doubles: %s calls %s with a computed value in %s, which it reads' % (name, callee, ', '.join(both)))
        report.append('calls %s (FP arguments: %s; computed at the call: %s)'
                      % (callee, ', '.join(sorted(takes, key=lambda r: int(r[1:]))) or 'none',
                         ', '.join(sorted(calls[callee], key=lambda r: int(r[1:]))) or 'none'))
    return report


def main():
    args = sys.argv[1:]
    gen, out_path, check, names, cut = GEN, OUT, False, [], None
    while args:
        a = args.pop(0)
        if a == '--gen':
            gen = args.pop(0)
        elif a == '--out':
            out_path = args.pop(0)
        elif a == '--check':
            check = True
        elif a == '--cut':
            cut = args.pop(0)
        else:
            names.append(a)
    if not names:
        sys.exit(__doc__ or 'usage: fp_doubles.py [--gen DIR] [--out FILE] [--check] sub_X ...')
    files = sorted(f for f in os.listdir(gen) if re.match(r'\w+_recomp(\.\d+|_[0-9A-F]{8})\.cpp$', f))
    if not files:
        sys.exit('fp_doubles: no recompiled files in ' + gen)
    define = re.compile(r'^DEFINE_REX_FUNC\((\w+)\) \{$', re.M)
    where = {}       # every function of the module -> its file
    bodies = {}      # name -> (file, text)
    for f in files:
        for n in define.findall(open(os.path.join(gen, f), encoding='utf-8').read()):
            where[n] = f
    starts = {n for n in where if n.startswith('sub_')}

    def body_of(name):
        if name not in bodies:
            if name not in where:
                sys.exit('fp_doubles: %s is not in %s' % (name, gen))
            text = open(os.path.join(gen, where[name]), encoding='utf-8').read()
            a = text.index('\nDEFINE_REX_FUNC(%s) {\n' % name) + 1
            bodies[name] = (where[name], text[a:text.index('\n}\n', a) + 3])
        return bodies[name]

    if cut:
        os.makedirs(cut, exist_ok=True)
        for name in names:
            f, text = body_of(name)
            with open(os.path.join(cut, 'mx_%s.cpp' % name), 'w', encoding='utf-8', newline='\n') as fh:
                fh.write(text)
            print('fp_doubles: %s (%s, %d lines) -> %s' % (name, f, text.count('\n'), os.path.join(cut, 'mx_%s.cpp' % name)))
        return
    parts = []
    helpers = []
    externs = set()
    summary = []
    for name in names:
        f, text = body_of(name)
        lines = text.split('\n')
        mnemonics = [m.group(1) for m in (re.match(r'^\t// (\w+)\.?(?:\s|$)', l) for l in lines) if m]
        refused = sorted(set(mnemonics) & REFUSED)
        if refused:
            sys.exit('fp_doubles: %s has %s: not a function for this tool' % (name, ', '.join(refused)))
        if 'inl_sub_' in text:
            sys.exit('fp_doubles: %s calls an inlined leaf copy (inl_sub_): not handled' % name)
        report = dataflow(name, lines, body_of)
        new, count = drop_round_trips(text)
        if KEY in new or count == 0:
            sys.exit('fp_doubles: %s: %d round trips removed, some left' % (name, count))
        for m in HELPER.finditer(new):
            h = '__%s%s_%s' % m.groups()
            if h not in helpers:
                helpers.append(h)
        new = HELPER.sub(lambda m: 'fpd_%s%s_%s(ctx, base)' % m.groups(), new)
        externs.update(re.findall(r'(?<![\w])((?:__imp__)?sub_[0-9A-F]{8})\(ctx, base\)', new))
        new = new.replace('DEFINE_REX_FUNC(%s) {' % name, 'MF2_FPD_FUNC(fpd_%s) {' % name, 1)
        digest = hashlib.sha1(text.encode('utf-8')).hexdigest()[:16]
        singles = len([m for m in mnemonics if m in ('fadds', 'fsubs', 'fmuls', 'fdivs', 'fmadds', 'fmsubs',
                                                      'fnmadds', 'fnmsubs')])
        head = ['// %s: from %s (sha1 %s), %d instructions, %d of them single-precision arithmetic, %d round trips '
                'removed.' % (name, f, digest, len(mnemonics), singles, count)]
        head += ['//   ' + r for r in report]
        summary.append('%s: %s' % (name, '; '.join([head[0][len(name) + 5:]] + report)))
        parts.append('\n'.join(head) + '\n' + new)
    helper_parts = []
    for h in helpers:
        f, text = body_of(h)
        if KEY in text or re.search(r'\(ctx, base\)', text.split('\n', 1)[1]):
            sys.exit('fp_doubles: %s is not a plain save/restore helper' % h)
        helper_parts.append(text.replace('DEFINE_REX_FUNC(%s) {' % h, 'MF2_FPD_HELPER(fpd_%s) {' % h[2:], 1))
    # A constant that is another function's address would make tools/direct_calls.py count that function as hooked
    # (it reads the sources for 8xxxxxxx numbers): none may be in the code.
    body_text = '\n'.join(parts + helper_parts)
    code_only = re.sub(r'__imp__sub_[0-9A-F]{8}', ' ', re.sub(r'//[^\n]*', ' ', body_text))
    for m in set(re.findall(r'(?<![0-9A-Fa-f])(8[2-9][0-9A-Fa-f]{6})(?![0-9A-Fa-f])', code_only)):
        if 'sub_' + m.upper() in starts and 'sub_' + m.upper() not in names:
            sys.exit('fp_doubles: the constant %s is the address of another function (direct_calls.py would count it '
                     'as hooked): write it another way' % m)
    out = ['// mf2_nx: made by tools/fp_doubles.py from the generated code as built. Do not edit: run the tool again.',
           '//   python3 tools/fp_doubles.py ' + ' '.join(names),
           '// Copies of recompiled functions without the round trip to float after each single-precision instruction',
           '// (double(float(EXPR)) is (EXPR)): the values are doubles from their load to their store.',
           '#define MF2_FPD_FUNC(name) static void name(PPCContext& __restrict ctx, uint8_t* base)',
           '#define MF2_FPD_HELPER(name) static inline void name(PPCContext& __restrict ctx, uint8_t* base)',
           '']
    out += ['REX_EXTERN(%s);' % e for e in sorted(externs)]
    out += ['', '// The register save/restore helpers these functions call, as the module has them.']
    out += helper_parts
    out += parts
    out += ['#undef MF2_FPD_FUNC', '#undef MF2_FPD_HELPER', '']
    result = '\n'.join(out)
    for s in summary:
        print(s)
    if check:
        try:
            same = open(out_path, encoding='utf-8').read() == result
        except OSError:
            same = False
        print('fp_doubles: %s %s' % (out_path, 'is current' if same else 'IS NOT what the tool writes now'))
        sys.exit(0 if same else 1)
    # The same content leaves the file as it is (its time is what makes the build compile the hooks again), only
    # touched when the tool is newer.
    if os.path.isfile(out_path) and open(out_path, encoding='utf-8').read() == result:
        if os.path.getmtime(out_path) < os.path.getmtime(os.path.abspath(__file__)):
            os.utime(out_path)
        print('fp_doubles: %s is current' % out_path)
        return
    with open(out_path, 'w', encoding='utf-8', newline='\n') as fh:
        fh.write(result)
    print('fp_doubles: wrote %s (%d functions, %d helpers, %d lines)' % (out_path, len(names), len(helpers),
                                                                           result.count('\n')))


if __name__ == '__main__':
    main()
