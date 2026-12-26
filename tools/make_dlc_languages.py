#!/usr/bin/env python3
"""Mafia II, Xbox 360, the release with Polish, Czech and Russian: takes these languages out of its DLCs, for the DLCs of the
release with English, German and Italian.

Put this file next to the extracted DLC folders of the release with Polish, Czech and Russian (long names of digits and letters,
each with a file named content) and run it. The DLCs of the other release are not needed.

It makes the folder "out" next to itself, with a folder for each DLC that has these languages (Jimmy's Vendetta, Joe's Adventures,
The Betrayal of Jimmy), named as in the release with English, German and Italian:
  sds_pl, sds_cz, sds_ru   as they are
  content                  the list of the DLC's files, with all eight languages
Copy what is in "out" into the folder with the other release's DLCs and let it replace the three content files.

The DLC folders are not changed. Files already in "out" are kept, so it can be run again after an interruption.
"""
import hashlib
import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
NEW = ('sds_pl', 'sds_cz', 'sds_ru')
# The other release's languages: how a content file calls them, and the ends of their folders' names
OLD = {'English': 'en', 'French': 'fr', 'Italian': 'it', 'German': 'de', 'Spanish': 'spa'}

# For each DLC what the other release has different: its folder's name, attributes of the first line, entries (after which one,
# the entry); and the SHA-256 of the finished content file.
DLCS = {
    "Jimmy's Vendetta": (
        '26471AA1DC2FEEFF65C1DF2CDA427E7852553D2754',
        {'Order': '11', 'Id': '11', 'LangVersion': '1', 'BuildVersion': 'BOREK',
         'BuildInfo': 'GE 24200 SDS 65487 - build date Monday, July 12, 2010 8:24 PM'},
        [], 'e9fb7ebd6b58864871f6c01f524eb6ab47790b4fe55506278506523306a26ad3'),
    "Joe's Adventures": (
        '9FE613DEEC585142474A3A2AA07CC063DD03AAF754',
        {'Order': '28', 'Id': '28', 'LangVersion': '1', 'BuildVersion': 'matous',
         'BuildInfo': 'GE 174 SDS 452 - build date Tuesday, September 21, 2010 5:48 PM'},
        [('/patches/sds/city/foundry_z.sds.patch', '/patches/sds/city/fr_distillery_g.sds.patch')],
        '0d9f2dcfc6b5b81691aabf12c91a051d90837eaa4be1279633134b9b59b96e32'),
    'The Betrayal of Jimmy': (
        'A0E2C50D5FB619CF11255EE9415589FB3AE2ECCF54',
        {'Order': '61', 'Id': '61', 'LangVersion': '1', 'BuildVersion': 'michaela',
         'BuildInfo': 'GE 1 SDS 1 - build date Tuesday, October 19, 2010 12:46 PM'},
        [], 'ee9b21dc7507fafc5e87b4c1137d6fdec0cda86067f064b0c0dd725cbf3e3c63'),
}


def copy_new(src, dst):
    """Copies a file unless it is there with the same size; under a temporary name first, so that a stopped copy never looks
    finished. Returns 1 when it copied."""
    if os.path.isfile(dst) and os.path.getsize(dst) == os.path.getsize(src):
        return 0
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copyfile(src, dst + '.part')
    os.replace(dst + '.part', dst)
    return 1


def packages():
    """{name of the DLC: (its folder, the lines of its content file)}, DLCs with Polish, Czech or Russian only"""
    out = {}
    for d in sorted(os.listdir(ROOT)):
        path = os.path.join(ROOT, d, 'content')
        if not os.path.isfile(path) or not os.path.isdir(os.path.join(ROOT, d, 'sds_ru')):
            continue
        with open(path, 'rb') as f:
            lines = f.read().decode('utf-8-sig').split('\r\n')
        m = re.match(r'<Package Name="([^"]*)"', lines[0])
        if m and m.group(1) in DLCS:
            out[m.group(1)] = (os.path.join(ROOT, d), lines)
    return out


def mounts(lines):
    """[(TriggerId, Src, first line, last line)]"""
    out, first = [], None
    for i, l in enumerate(lines):
        s = l.strip()
        if re.match(r'<Mount[ >]', s):
            first, trigger, src = i, (re.findall(r'TriggerId="([^"]*)"', s) or [''])[0], ''
        elif s.startswith('<Src>'):
            src = s[5:-6]
        elif s == '</Mount>':
            out.append((trigger, src, first, i))
    return out


def name_of(line):
    m = re.search(r'<File Name="([^"]*)"', line)
    return m.group(1) if m else ''


def all_languages(lines, attributes, entries):
    """The content file with the other release's languages too. Every language has the same files, so theirs are Russian's."""
    russian = {(t[:-len('Russian')], src): [l for l in lines[a:b] if name_of(l)]
               for t, src, a, b in mounts(lines) if t.endswith('Russian')}
    fill = {}  # the line of an empty list -> its entries
    for trigger, src, a, b in mounts(lines):
        for language, end in OLD.items():
            if not trigger.endswith(language) or not re.match(r'/sds_%s(/|$)' % end, src):
                continue
            same = russian.get((trigger[:-len(language)], src.replace('/sds_' + end, '/sds_ru', 1)))
            for i in range(a, b):
                if same and lines[i].strip() == '<Files />':
                    fill[i] = same
    head = lines[0]
    for k, v in attributes.items():
        head = re.sub(r' %s="[^"]*"' % k, lambda m: ' %s="%s"' % (k, v), head, count=1)
    new = re.compile(r'_(ru|pl|cz)/')
    out, i = [head], 1
    while i < len(lines):
        l = lines[i]
        if i in fill:
            lead = l[:len(l) - len(l.lstrip())]
            out += [lead + '<Files>'] + fill[i] + [lead + '</Files>']
        elif new.match(name_of(l)):
            j = i
            while new.match(name_of(lines[j])):
                j += 1
            for r in lines[i:j]:
                if '"_ru/' in r:
                    out += [r.replace('"_ru/', '"_%s/' % end) for end in OLD.values()]
            out += lines[i:j]
            i = j
            continue
        else:
            out.append(l)
            for after, entry in entries:
                if name_of(l) == after:
                    out.append(l.replace(after, entry))
        i += 1
    return out


def main():
    found = packages()
    if not found:
        sys.exit('There is no DLC folder with Polish, Czech and Russian next to this script.')
    bad = 0
    for name, (folder, attributes, entries, sha256) in DLCS.items():
        if name not in found:
            print('%s: not here' % name)
            continue
        source, lines = found[name]
        data = ('\ufeff' + '\r\n'.join(all_languages(lines, attributes, entries))).encode('utf-8')
        if hashlib.sha256(data).hexdigest() != sha256:
            print('%s: its content file is not the one of the known release. Skipped.' % name)
            bad += 1
            continue
        there = {os.path.relpath(os.path.join(d, f), source).replace(os.sep, '/').lower()
                 for d, _, files in os.walk(source) for f in files}
        listed = {(src + name_of(l)).lstrip('/').lower() for _, src, a, b in mounts(lines) for l in lines[a:b] if name_of(l)}
        listed = {n for n in listed if n.startswith(tuple(d + '/' for d in NEW))}
        missing = sorted(listed - there)
        if missing:
            print('%s: %d files are missing (%s ...). Skipped.' % (name, len(missing), missing[0]))
            bad += 1
            continue
        out = os.path.join(ROOT, 'out', folder)
        files = copied = 0
        for language in NEW:
            for d, _, names in os.walk(os.path.join(source, language)):
                for f in names:
                    path = os.path.join(d, f)
                    files += 1
                    copied += copy_new(path, os.path.join(out, os.path.relpath(path, source)))
                    print('\r%s: %d files' % (name, files), end='', flush=True)
        with open(os.path.join(out, 'content'), 'wb') as f:  # last: it lists the others
            f.write(data)
        print('\r%s: %d files, %d of them copied now -> out/%s' % (name, files, copied, folder))
    if bad:
        sys.exit('Not everything was made.')
    print('Done. Copy what is in "out" into the folder with the DLCs of the other release and replace the content files there.')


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
