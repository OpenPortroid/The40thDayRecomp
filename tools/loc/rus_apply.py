"""Russian .int files from the English ones and translation patches.

usage: py tools/loc/rus_apply.py <english int dir> <out dir> <patch dir>...

The English .int files are the game's (tools/loc/coalesced.py writes them out
of Coalesced.int, UTF-8). A patch (<name>.int in a patch dir, UTF-8; a later dir's lines win) has
[Section] lines and Key=Value lines with the Russian values; a key that comes
more than once in a section is matched in order. The output is the English
file with those values (what port/localization/rus holds and
game_language.cpp merges into Coalesced.int). Prints the patch lines that
match nothing and how many lines each file has left in English.
"""
import collections, os, re, sys


def lines_of(path):
    return open(path, encoding='utf-8-sig').read().split('\n')


def entries(lines):
    """(index, section, key, occurrence) of each Key=Value line."""
    sec = ''; occ = collections.Counter()
    for i, line in enumerate(lines):
        s = line.strip()
        if s.startswith('['):
            sec = s; occ.clear(); continue
        if not s or s.startswith(';') or '=' not in s:
            continue
        k = line.split('=', 1)[0].strip()
        yield i, sec, k, occ[k]
        occ[k] += 1


def quoted(v):
    v = v.strip()
    return len(v) >= 2 and v[0] == '"' and v[-1] == '"'


def main(en_dir, out_dir, *patch_dirs):
    os.makedirs(out_dir, exist_ok=True)
    names = sorted({n for d in patch_dirs for n in os.listdir(d) if n.lower().endswith('.int')})
    for name in names:
        en = lines_of(os.path.join(en_dir, name))
        english = {(sec.lower(), k.lower(), n): en[i].split('=', 1)[1].strip() for i, sec, k, n in entries(en)}
        values = {}
        for d in patch_dirs:
            if not os.path.isfile(os.path.join(d, name)):
                continue
            patch = lines_of(os.path.join(d, name))
            for i, sec, k, n in entries(patch):
                v = patch[i].split('=', 1)[1].strip()
                key = (sec.lower(), k.lower(), n)
                # A base file's line still in English is not a translation.
                if english.get(key) != v:
                    values[key] = v
        out = list(en); used = set(); left = 0
        for i, sec, k, n in entries(en):
            key = (sec.lower(), k.lower(), n)
            old = en[i].split('=', 1)[1]
            if key not in values:
                if re.search('[A-Za-z]', old):
                    left += 1
                continue
            used.add(key)
            v = values[key]
            # The English line's quotes, whether the patch has them or not.
            if quoted(old) and not quoted(v):
                v = '"' + v + '"'
            elif not quoted(old) and quoted(v):
                v = v[1:-1]
            out[i] = en[i].split('=', 1)[0] + '=' + v
        for key in values:
            if key not in used:
                print(f'{name}: {key[0]} {key[1]} #{key[2]} matches nothing')
        open(os.path.join(out_dir, name), 'w', encoding='utf-8', newline='').write('\n'.join(out))
        print(f'{name}: {len(used)} translated, {left} left in English')


if __name__ == '__main__':
    main(*sys.argv[1:])
