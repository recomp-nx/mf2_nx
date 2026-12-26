#!/usr/bin/env python3
"""Mafia II, Xbox 360, the release with Polish, Czech and Russian: makes the folder sds_ru.

Put this file into the root of that release's extracted disc (next to default.xex, sds, sds_pl and sds_cz) and run it.

On that disc Russian has no folder of its own: it is in sds, together with everything all languages share. sds_ru gets the
archives the other language folders have, copied from sds, and sds/info without its default flag. Nothing else on the disc is
changed. Files already in sds_ru are kept, so it can be run again after an interruption.
"""
import os
import shutil
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))


def copy_new(src, dst):
    """Copies a file unless it is there with the same size; under a temporary name first, so that a stopped copy never looks
    finished. Returns 1 when it copied."""
    if os.path.isfile(dst) and os.path.getsize(dst) == os.path.getsize(src):
        return 0
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst + '.part')
    os.replace(dst + '.part', dst)
    return 1


def main():
    sds, out = os.path.join(ROOT, 'sds'), os.path.join(ROOT, 'sds_ru')
    if not os.path.isfile(os.path.join(sds, 'info')):
        sys.exit('There is no sds folder with a file named info next to this script.')
    with open(os.path.join(sds, 'info'), 'rb') as f:
        info = f.read()
    if b'<id>Russian</id>' not in info:
        sys.exit('The sds folder here is not Russian: this is not the disc with Polish, Czech and Russian.')
    other = next((d for d in ('sds_pl', 'sds_cz') if os.path.isdir(os.path.join(ROOT, d))), None)
    if not other:
        sys.exit('There is no sds_pl or sds_cz next to this script: the list of archives comes from there.')
    folder = os.path.join(ROOT, other)
    names = sorted(os.path.relpath(os.path.join(d, f), folder) for d, _, files in os.walk(folder) for f in files)
    names = [n for n in names if n != 'info']
    missing = [n for n in names if not os.path.isfile(os.path.join(sds, n))]
    if missing:
        sys.exit('%d archives of %s are not in sds (%s ...). Nothing was copied.' % (len(missing), other, missing[0]))
    copied = 0
    for i, n in enumerate(names, 1):
        copied += copy_new(os.path.join(sds, n), os.path.join(out, n))
        print('\r%d of %d' % (i, len(names)), end='', flush=True)
    # Written last: the game takes a folder with an info file for a language.
    with open(os.path.join(out, 'info'), 'wb') as f:
        f.write(info.replace(b'<default>true</default>', b'<default>false</default>'))
    print('\nDone: sds_ru has %d archives, %d of them copied now.' % (len(names), copied))


if __name__ == '__main__':
    try:
        main()
    except SystemExit as e:
        if e.code:
            print(e.code)
        code = 1 if e.code else 0
    else:
        code = 0
    if sys.stdin and sys.stdin.isatty():
        input('Press Enter to close.')
    sys.exit(code)
