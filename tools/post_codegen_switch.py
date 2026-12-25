#!/usr/bin/env python3
"""mf2 (2026-10-23): the post-codegen passes of the Switch build, only those proven exact on this tree.

Each was checked the same way: the processed tree against a fresh codegen, line by line, every changed line turned
back into its original by the pass's own definition; and the new form against the old on AArch64 with the Switch
compiler and flags (qemu-aarch64):
  - vec_byteswap.py       guest vector byte reversals without the table lookup (66,563 sites) and the mask-table
                          shuffles as one TBL (4,751): every table row, 3.3M comparisons, 0 differences;
  - vperm_one_source.py   a vperm of one register as one TBL (1,525): every control byte in every lane, 0 differences;
  - float_loads.py        single-precision loads swapped in the vector unit (35,567; the load kept volatile, as every
                          guest load here): 16M loads, flush to zero off and on, 0 differences; the integer statement
                          it removes is never read again (checked over all 36,173 sites);
  - vsel_neon.py          vsel as one NEON bit select (3,022): 1M comparisons, 0 differences;
  - vec_neon_forms.py     (2026-10-24) vslw without simde's second count check (485), vupkd3d128 types 0 and 4 as
                          TBL / SXTL (887), the scaled vcsxwfp / vcuxwfp as one SCVTF #n (736): 124M comparisons
                          (every rounding mode, flush to zero off and on), 0 differences
                          (sdk/tests/vec_neon_forms_test.cpp);
  - store_cards.py        (2026-10-24, last) every guest store outside the stack also zeroes its 4 KB page's card
                          (131,243 scalar, 32,195 vector, 445 stwcx./stdcx., 36 dcbz; 134,950 stack stores left plain),
                          so Renut proves its cached vertex, index and texture copies by the cards instead of hashing
                          them again (mf2_renut_store_cards). A card is a byte in the guest window's first MB, which
                          the game never uses: the game's own memory is written exactly as before. The host writers of
                          guest memory mark theirs too (the SDK's CRT hooks and file reads, mf2_native_crt / _zlib /
                          _vmath, the memexport results); mf2_renut_store_cards_verify=true hashes every copy the
                          cards prove and logs any that changed under clean cards ("[cards] ... marks none").
The other steps of tools/post_codegen.py are not run: they were written for an older layout of the generated code and
none has been checked on this one.

Every pass is idempotent; a second run changes nothing. Run on a fresh codegen (build_switch.py does).
  python tools/post_codegen_switch.py --gen app/generated/default [--force]

mf2 (2026-10-25): skipped when nothing changed since its last run: post_codegen_switch.stamp in the generated
folder holds what the tree looked like when the passes finished (the number of generated .cpp / .h files, the latest
modification time among them, their total size) and a hash of the pass scripts. A codegen that wrote any file, a
changed pass, or a file edited by hand runs them all again (on the whole tree: they are idempotent); --force always.
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import time

TOOLS = os.path.dirname(os.path.abspath(__file__))
# mf2 (2026-12-06, from FNXF XIII-2's C-6): inline_leaves.py runs twice: --restore first (the other passes must
# not see its copies), and its copies just before store_cards.py (which then cards the copies too).
INLINE_RESTORE = 'inline_leaves.py --restore'
# mf2 (2026-12-06, from renut_nx_ultimate_base's port 469): tail_calls.py --restore first (the other passes see
# only the generator's form), its guaranteed tail calls last.
PASSES = ['tail_calls.py --restore', 'edge_census.py --restore', INLINE_RESTORE,
          # mf2_nx (2026-12-20, from renut_nx_ultimate_base): the late steps' own forms out first, so that every other
          # pass sees the generator's statements (each puts its forms back at the end, below)
          'interlocked.py --restore', 'byte_loops.py --restore', 'vec_unaligned_loads.py --restore',
          'dead_lr_stores.py --restore',  # mf2_nx (2026-12-18): the other passes see the generator's return-address stores
          'prefetch_ahead.py --restore',  # mf2_nx (2026-12-20): no other pass sees the prefetch statements (put in last)
          'vec_byteswap.py', 'vperm_one_source.py',
          'ro_constants.py',  # mf2 (2026-12-06, from FNXF XIII-2's C-1): loads from the image's read-only data folded
          'float_loads.py', 'vsel_neon.py', 'vec_neon_forms.py',
          'spin_waits.py',  # mf2 (2026-12-05): app/spin_waits.txt (the vfx-qix-effect workers' polling waits)
          # mf2 (2026-12-06, from FNXF XIII-2's 2026-11-18): every bctrl site tagged (the census, only with
          # REX_INDIRECT_CENSUS_ON), the census's promotions (app/indirect_promotions.txt) applied; then the calls of
          # functions without a hook made direct (__imp__sub_X: inlinable). indirect_calls.py before direct_calls.py.
          # mf2 (2026-12-06, from FNXF XIII-2's 2026-11-18, another port's CPU passes): guest CAS without the legacy
          # barrier, the mfmsr / mtmsrd pairs as fences; after direct_calls: guest loads not volatile but re-read at
          # every loop head (pch_no_volatile + loop_barriers), loop and leaf locals.
          'guest_cas.py', 'msr_fences.py',
          'indirect_calls.py', 'direct_calls.py',
          'pch_no_volatile.py', 'loop_barriers.py', 'loop_locals.py', 'leaf_locals.py',
          # mf2 (2026-12-06, from FNXF XIII-2's 2026-11-19): register writes no reader can see left out (main
          # module only; app/dead_defs_off.txt keeps them, app/dead_defs_poison.txt poisons them for a test build)
          'leaf_dead_stores.py', 'dead_ctx_defs.py',
          'ro_constants_cfg.py',  # mf2 (2026-12-06, from FNXF XIII-2's C-1): the float constants behind a label (loop heads)
          # mf2 (2026-12-06, from renut_nx_ultimate_base's port 96 and M-24): single-precision arithmetic in float
          # where the guest code proves its inputs single (exact), the fused ones with three single inputs rounded once
          # (the Xenon's result); then the remaining fmadds / fmsubs rounded once when their inputs are floats at run time
          'single_floats.py --restore', 'fma_single.py --restore',  # A/B: both off
          # mf2_nx (2026-12-18): return-address stores nothing reads left out (REX_LR_DEAD; after direct_calls and the
          # locals, before inline_leaves' copies: the calls it reasons about are the __imp__ ones)
          'dead_lr_stores.py',
          'inline_leaves.py', 'store_cards.py',
          'inline_memcalls.py',  # mf2 (from FNXF XIII-2): memcpy / memset of a constant size inline (after store_cards)
          # mf2_nx (2026-12-20, from renut_nx_ultimate_base's game-code ideas 159 / 179, 181-185 and 207; late steps there
          # too, after the store cards): unaligned vector loads (lvlx / lvrx / vor) as one load, the compiler's inlined
          # byte loops (strcmp, strlen, memcmp, copies) eight bytes at a time, the interlocked loops (lwarx; addi;
          # stwcx.) as one exclusive pair. Each: MF2_<NAME>=0 in the environment leaves it out, an #else keeps the old
          # statements (REX_INTERLOCKED_OFF at compile time), --restore takes it back out.
          'vec_unaligned_loads.py', 'byte_loops.py', 'interlocked.py',
          # mf2_nx (2026-12-20, from renut_nx_ultimate_base's game-code ideas 174-177): the prefetch rules of
          # app/config/prefetch_ahead.txt (the memory search on Xenia recordings) at their guest loads, each statement
          # behind the cvar mf2_prefetch_ahead; last, on the statements as the build compiles them. MF2_PREFETCH_AHEAD=0
          # in the environment leaves them out.
          'prefetch_ahead.py',
          # mf2 (2026-12-12): the direct-call sites tagged for the edge census, last (only while
          # app/edge_census_on.txt exists; --restore at the start takes the tags out again)
          'edge_census.py',
          ]  # tail_calls.py (the guaranteed tail calls, last) not run: no gain at the save, one boot hang


# The recompiled functions app/src/cpu/mf2_fmod_doubles.cpp takes copies of (computing in double precision), by module:
# tools/fp_doubles.py makes them from the module's code as the passes left it, into its generated folder.
DOUBLES = {'Mafia2_ReleaseDLL.xex': ('mf2_fmod_doubles_bodies.inc', ['sub_8893E450', 'sub_88940810', 'sub_88930660'])}


STAMP = 'post_codegen_switch.stamp'
# mf2 (2026-12-06): the census's promotions (tools/indirect_promotions.py); absent = tagging only. mf2_nx (2026-12-13):
# one list for all modules, given to every tree (indirect_calls.py takes the lines of its own image).
RO_IMAGE = os.path.join(os.path.dirname(TOOLS), 'out', 'default_image.bin')
RO_XEX = os.path.join(os.path.dirname(TOOLS), 'app', 'assets', 'default.xex')
MANIFEST = os.path.join(os.path.dirname(TOOLS), 'app', 'mf2_manifest.toml')


def module_image(gen):
    """mf2_nx (2026-12-13): the image dump and XEX of the module whose tree `gen` is, from app/mf2_manifest.toml: the
    entry point's tree has out/default_image.bin, a [[modules]] tree out/default_image.<its XEX's stem>.bin (the code
    generator writes both with REXGLUE_DUMP_IMAGE, sdk/src/codegen/project_recompiler.cpp). The image passes
    (ro_constants, leaf_dead_stores, dead_ctx_defs, ro_constants_cfg) run on every module with its own image: Mafia II's
    game code is the release DLL's. (None, None) for a tree the manifest does not name.
    The disc XEX is given for its import records although the code is the title update's: the records' addresses on
    the patched images are the disc headers' (every record-like word of the patched images' import areas is one of
    them)."""
    index, xex = module_of(gen)
    if xex is None:
        return None, None
    if index == 0:
        return RO_IMAGE, xex
    stem = os.path.splitext(os.path.basename(xex))[0]
    return os.path.join(os.path.dirname(TOOLS), 'out', 'default_image.%s.bin' % stem), xex


def module_of(gen):
    """mf2_nx (2026-12-13): (the module's place in app/mf2_manifest.toml: 0 the entry point, 1.. its [[modules]] in
    order; the module's XEX) for the tree `gen`, (None, None) for a tree the manifest does not name."""
    import tomllib
    app = os.path.join(os.path.dirname(TOOLS), 'app')
    with open(MANIFEST, 'rb') as f:
        m = tomllib.load(f)
    want = os.path.normcase(os.path.abspath(gen))
    for index, mod in enumerate([m['entrypoint']] + m.get('modules', [])):
        if os.path.normcase(os.path.abspath(os.path.join(app, mod['out_directory_path']))) == want:
            return index, os.path.join(app, mod['file_path'])
    return None, None


# mf2_nx (2026-12-13): each module's own C runtime memcpy / memset for inline_memcalls.py (LIBCMT of XDK 9328, the
# same bytes as FF XIII's 0x829715A0 / 0x82971500 and LR's 0x82D21E80 / 0x82D21D50 in all three modules: compared
# instruction by instruction, 290 and 40 of 290 and 40 equal).
MEMCALLS = {'default.xex': ('82024BC0', '82024470'), 'Mafia2LoaderLib.xex': ('831F3420', '831F3140'),
            'Mafia2_ReleaseDLL.xex': ('88D94C30', '88D947F0')}
PROMOTIONS = os.path.join(os.path.dirname(TOOLS), 'app', 'indirect_promotions.txt')


def tree_state(gen):
    """The generated .cpp / .h files: count, latest modification time (ns), total size."""
    count = size = latest = 0
    with os.scandir(gen) as it:
        for e in it:
            if e.is_file() and e.name.endswith(('.cpp', '.h')):
                st = e.stat()
                count += 1
                size += st.st_size
                latest = max(latest, st.st_mtime_ns)
    return {'files': count, 'latest_mtime_ns': latest, 'bytes': size}


def tree_snapshot(gen):
    """mf2_nx (2026-12-14): every generated .cpp / .h file's content hash and times, taken before the passes."""
    snap = {}
    with os.scandir(gen) as it:
        for e in it:
            if e.is_file() and e.name.endswith(('.cpp', '.h')):
                st = e.stat()
                with open(e.path, 'rb') as f:
                    snap[e.path] = (hashlib.sha256(f.read()).digest(), st.st_atime_ns, st.st_mtime_ns)
    return snap


def give_times_back(snap):
    """mf2_nx (2026-12-14): a file the passes left with the content it had before them gets its old times back.
    inline_leaves.py (--restore at the start, its copies again at the end), edge_census.py and others write a file
    twice to the same content: the new time alone made the Switch build compile all of the game's code after any change
    of the hooked set (252 of 252 files of the release tree, about 30 minutes, for some 13 files really changed). A file
    with its old content and old time is the file the last build compiled; any other keeps its new time."""
    kept = 0
    for path, (digest, atime, mtime) in snap.items():
        try:
            st = os.stat(path)
            if st.st_mtime_ns == mtime:
                continue
            with open(path, 'rb') as f:
                if hashlib.sha256(f.read()).digest() != digest:
                    continue
            os.utime(path, ns=(atime, mtime))
            kept += 1
        except OSError:
            continue
    return kept


def module_range(gen):
    """mf2_nx (2026-12-16): the guest addresses of the module whose tree `gen` is: from the lowest function its headers
    declare, down to its 16 MB boundary (each module's image starts there: 0x82000000, 0x83000000, 0x88000000), for the
    length of its image dump. None without the dump (then every address counts, as before)."""
    image, _ = module_image(gen)
    if not image or not os.path.isfile(image):
        return None
    low = None
    for f in os.listdir(gen):
        if f.endswith('.h') and '_funcs' in f:
            with open(os.path.join(gen, f), encoding='utf-8', errors='ignore') as fh:
                for m in re.finditer(r'DECLARE_REX_FUNC\(sub_([0-9A-F]{8})\)', fh.read()):
                    a = int(m.group(1), 16)
                    low = a if low is None else min(low, a)
    if low is None:
        return None
    base = low & ~0xFFFFFF
    return base, base + os.path.getsize(image)


def scripts_hash(gen):
    h = hashlib.sha256()
    # mf2_nx (2026-12-20): and the helper modules the passes import (guest_values.py: vec_unaligned_loads.py's)
    for name in sorted(set(p.split()[0] for p in PASSES) | {os.path.basename(__file__), 'guest_values.py'}):
        with open(os.path.join(TOOLS, name), 'rb') as f:
            h.update(name.encode() + b'\0' + f.read())
    # mf2 (2026-12-06): direct_calls.py depends on the hooks in the sources, indirect_calls.py on the list
    # mf2_nx (2026-12-16; the user: "Can't we do something to speed up post codegen?"): only the addresses named in the
    # sources that are this module's (its image's range): a hook in the release DLL no longer runs every pass again on
    # default.xex's and Mafia2LoaderLib's trees, where nothing can change (each module's code calls its own functions
    # only; an address of another module is not in its image).
    sys.path.insert(0, TOOLS)
    import direct_calls
    names = direct_calls.hooked()
    span = module_range(gen)
    if span:
        names = {n for n in names if span[0] <= int(n[4:], 16) < span[1]}
    h.update('\n'.join(sorted(names)).encode())
    if os.path.isfile(PROMOTIONS):
        with open(PROMOTIONS, 'rb') as f:
            h.update(f.read())
    # mf2_nx (2026-12-20): the prefetch rules and their switch (a changed rule runs the passes again)
    rules = os.path.join(os.path.dirname(TOOLS), 'app', 'config', 'prefetch_ahead.txt')
    if os.path.isfile(rules):
        with open(rules, 'rb') as f:
            h.update(f.read())
    h.update(b'prefetch_ahead_off' if os.environ.get('MF2_PREFETCH_AHEAD', '1') == '0' else b'')
    # mf2_nx (2026-12-21): the other passes' environment switches too (before, setting one left the stamp as it was:
    # the build said "up to date" and kept the pass). Only a value other than the default is hashed, so the stamp of a
    # build without them does not change.
    for name, default in (('RENUT_VEC_UNALIGNED', '1'), ('RENUT_VEC_SPLAT_LOAD', '1'), ('RENUT_BYTE_LOOPS', '1'),
                          ('MF2_BYTE_LOOPS', '1'), ('RENUT_INTERLOCKED', '1'), ('MF2_INTERLOCKED', '1'),
                          ('RENUT_MEMCALLS_AUTO', '1'), ('RENUT_MEMCALLS_MAX', '256')):
        value = os.environ.get(name, default)
        if value != default:
            h.update(('%s=%s' % (name, value)).encode())
    # mf2 (2026-12-12): the edge census's switch (tools/edge_census.py tags only while the file exists)
    h.update(b'edge_census_on' if os.path.isfile(os.path.join(os.path.dirname(TOOLS), 'app', 'edge_census_on.txt')) else b'')
    return h.hexdigest()


def make_doubles(gen, passes_ran):
    """The module's double-precision copies (DOUBLES), made again when the passes ran or when they or the tool changed."""
    _, xex = module_of(gen)
    if not xex or os.path.basename(xex) not in DOUBLES:
        return
    name, functions = DOUBLES[os.path.basename(xex)]
    out, tool = os.path.join(gen, name), os.path.join(TOOLS, 'fp_doubles.py')
    if not passes_ran and os.path.isfile(out) and os.path.getmtime(out) >= os.path.getmtime(tool):
        return
    if subprocess.run([sys.executable, tool, '--gen', gen, '--out', out] + functions).returncode != 0:
        sys.exit('post_codegen_switch: fp_doubles.py failed')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--gen', required=True)
    ap.add_argument('--force', action='store_true', help='run the passes even when the stamp says nothing changed')
    a = ap.parse_args()
    stamp_path = os.path.join(a.gen, STAMP)
    want = {'scripts': scripts_hash(a.gen), 'tree': tree_state(a.gen)}
    if not a.force and os.path.isfile(stamp_path):
        try:
            with open(stamp_path, encoding='utf-8') as f:
                have = json.load(f)
        except (OSError, ValueError):
            have = None
        if have == want:
            print('post_codegen_switch: up to date (nothing generated or changed since the last run; --force to run)')
            make_doubles(a.gen, False)
            return
    # A run that stops half way must not leave a stamp saying it finished.
    if os.path.isfile(stamp_path):
        os.remove(stamp_path)
    snap = tree_snapshot(a.gen)
    try:
        run_passes(a)
    finally:
        # mf2_nx (2026-12-14): also after a failed pass (the files it left unchanged keep their times)
        kept = give_times_back(snap)
        changed = sum(1 for path in snap if os.path.isfile(path) and os.stat(path).st_mtime_ns != snap[path][2])
        print('post_codegen_switch: %d files changed by the passes; %d written to the same content got their old '
              'times back' % (changed, kept))
    # The generated pch must have every pass's definitions (a pass that rewrote the code without its macro breaks the
    # build only much later).
    pchs = [f for f in os.listdir(a.gen) if f.endswith('_pch.h')]
    pch = open(os.path.join(a.gen, pchs[0]), encoding='utf-8').read()
    for macro in ('REX_BSWAP128', 'REX_SHUFFLE_TABLE', 'REX_VPERM1', 'REX_LOAD_F32', 'REX_VSEL', 'REX_SLLV31',
                  'REX_CVT_SCALED', 'REX_VUPKD3D_COLOR', 'REX_CARD', 'REX_FADDS', 'REX_FMADDS_KNOWN', 'REX_FMADDS',
                  'REX_LR_DEAD'):
        if '#define ' + macro not in pch and '#define ' + macro + '(' not in pch:
            sys.exit('post_codegen_switch: the pch has no %s after the passes' % macro)
    make_doubles(a.gen, True)
    with open(stamp_path, 'w', encoding='utf-8') as f:
        json.dump({'scripts': want['scripts'], 'tree': tree_state(a.gen)}, f)
    print('post_codegen_switch: done (%s)' % ', '.join(PASSES))


def run_passes(a):
    """Every pass of PASSES on the tree a.gen, in order; a failed one ends the run."""
    for p in PASSES:
        args = ['--gen', a.gen] + p.split()[1:]
        if p == 'indirect_calls.py' and os.path.isfile(PROMOTIONS):
            # mf2_nx (2026-12-13): every module (indirect_calls.py takes the list's lines of its own image)
            args += ['--promote', PROMOTIONS]
        elif p in ('ro_constants.py', 'ro_constants_cfg.py', 'leaf_dead_stores.py', 'dead_ctx_defs.py'):
            # mf2_nx (2026-12-13): every module's tree, each with its own image dump and XEX (module_image); without the
            # dump (a codegen run without REXGLUE_DUMP_IMAGE) the pass is skipped, as before
            image, xex = module_image(a.gen)
            if not image or not os.path.isfile(image):
                print('post_codegen_switch: %s skipped (no image dump for %s: %s)' % (p, a.gen, image))
                continue
            if p == 'ro_constants.py':
                args = ['--gen', a.gen, '--image', image, '--xex', xex, '--no-ints']
            elif p == 'ro_constants_cfg.py':
                args = ['--gen', a.gen, '--image', image, '--xex', xex]
            else:
                args = ['--gen', a.gen, '--image', image]
        elif p == 'pch_no_volatile.py':
            args = [os.path.join(a.gen, f) for f in sorted(os.listdir(a.gen)) if f.endswith('_pch.h')]
        elif p == 'loop_barriers.py':
            args = [a.gen]
        elif p == 'inline_memcalls.py':
            # mf2_nx (2026-12-20): the module's known addresses and any routine found by its code ("auto", the base's
            # idea 59); a module the table does not name gets the ones found alone
            _, xex = module_of(a.gen)
            memcpy, memset = MEMCALLS.get(os.path.basename(xex) if xex else '', ('', ''))
            args = ['--gen', a.gen, '--memcpy', ('auto,' + memcpy).rstrip(','), '--memset', ('auto,' + memset).rstrip(',')]
        elif p == 'direct_calls.py':
            args = ['--redo', '--gen', a.gen]
        elif p == 'edge_census.py':
            # mf2_nx (2026-12-13): every module, each in its own range of site numbers (its place in the manifest)
            index, _ = module_of(a.gen)
            if index is None:
                print('post_codegen_switch: edge_census.py skipped (%s is not in the manifest)' % a.gen)
                continue
            args += ['--slice', str(index)]
        t0 = time.monotonic()
        r = subprocess.run([sys.executable, os.path.join(TOOLS, p.split()[0])] + args)
        # mf2_nx (2026-12-16): each pass's time, to see where a run's minutes go
        print('post_codegen_switch: %s took %.1f s' % (p, time.monotonic() - t0), flush=True)
        if r.returncode != 0:
            sys.exit('post_codegen_switch: %s failed (%d)' % (p, r.returncode))


if __name__ == '__main__':
    main()
