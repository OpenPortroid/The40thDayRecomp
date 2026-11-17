r"""Carry a PGO profile of the disc executable's recompiled code over to Title Update 3.

  python tools/pgo_remap.py [IN.profdata] [OUT.profdata]     (default: pgo\ao40.profdata in place, old one kept as .disc)

The recompiled functions are named by their guest address (__imp__sub_8XXXXXXX), and TU3 moved most of them, so a
profile taken before the update matches almost nothing. A record is renamed when tools\tumap.py finds its function
unchanged by the update (same code, moved): its generated C++ is the same, so its counters fit. Records of changed or
unknown functions are dropped. Clang checks each function's structural hash anyway and ignores a record that does not
fit. Records of the port's own code are kept as they are. Needs work\tumap.pkl (python tools/tumap.py build).
"""
import os
import re
import shutil
import subprocess
import sys

TOOLS = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(TOOLS)
sys.path.insert(0, TOOLS)
import tumap  # noqa: E402

PROFDATA = r'C:\Program Files\LLVM\bin\llvm-profdata.exe'
if not os.path.exists(PROFDATA):
    PROFDATA = 'llvm-profdata'
NAME = re.compile(r'^__imp__sub_([0-9A-F]{8})$')
GENERATED = os.path.join(ROOT, 'port', 'generated', 'default')


def current_functions():
    names = set()
    for f in os.listdir(GENERATED):
        if f.startswith('ao40recomp_recomp.') and f.endswith('.cpp'):
            with open(os.path.join(GENERATED, f), encoding='utf-8', errors='replace') as fh:
                for m in re.finditer(r'^DEFINE_REX_FUNC\(sub_([0-9A-F]{8})\)', fh.read(), re.M):
                    names.add(int(m.group(1), 16))
    return names


def records(text):
    """(name, body lines) of a text profile; the body keeps everything after the name up to the blank line."""
    lines = text.split('\n')
    i, n = 0, len(lines)
    header = []
    while i < n and lines[i].startswith(':'):
        header.append(lines[i])
        i += 1
    out = []
    while i < n:
        if not lines[i].strip():
            i += 1
            continue
        name, j = lines[i], i + 1
        while j < n and lines[j].strip():
            j += 1
        out.append((name, lines[i + 1:j]))
        i = j
    return header, out


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'pgo', 'ao40.profdata')
    dst = sys.argv[2] if len(sys.argv) > 2 else src
    work = os.path.join(ROOT, 'work', 'pgo_remap')
    os.makedirs(work, exist_ok=True)
    old_txt, new_txt = os.path.join(work, 'old.proftext'), os.path.join(work, 'new.proftext')
    subprocess.run([PROFDATA, 'merge', '--text', src, '-o', old_txt], check=True)
    header, recs = records(open(old_txt, encoding='utf-8', newline='').read().replace('\r\n', '\n'))

    m = tumap.Mapper()
    have = current_functions()
    kept, renamed, dropped, hot_total, hot_kept = [], 0, 0, 0, 0
    taken = {}
    for name, body in recs:
        g = NAME.match(name)
        if not g:
            kept.append((name, body))
            continue
        old = int(g.group(1), 16)
        count = max((int(x) for x in body if x.strip().isdigit() and len(x) < 21), default=0)
        hot_total += count
        new, how = m.code(old)
        ok = new is not None and how in ('unchanged function', 'between unchanged functions') and new in have
        if ok and new in taken:
            ok = False
        if not ok:
            dropped += 1
            continue
        taken[new] = old
        renamed += new != old
        hot_kept += count
        kept.append(('__imp__sub_%08X' % new, body))

    with open(new_txt, 'w', encoding='utf-8', newline='\n') as fh:
        for h in header:
            fh.write(h + '\n')
        for name, body in kept:
            fh.write(name + '\n' + '\n'.join(body) + '\n\n')
    if dst == src and not os.path.exists(src + '.disc'):
        shutil.copy2(src, src + '.disc')
    subprocess.run([PROFDATA, 'merge', new_txt, '-o', dst], check=True)
    subs = len(taken) + dropped
    print('recompiled functions in the profile: %d; kept %d (%d moved), dropped %d' % (subs, len(taken), renamed, dropped))
    print('their hottest counters kept: %.1f%%' % (100.0 * hot_kept / max(hot_total, 1)))
    print('written %s' % dst)


if __name__ == '__main__':
    main()
