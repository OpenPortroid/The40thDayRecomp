"""Make port/subtitles/ru_mat.tsv: ru.tsv with the lines of tools/subs/mat.tsv (the swearing kept).

usage: python -I tools/subs/mat.py
"""
import os
import re
import sys

here = os.path.dirname(os.path.abspath(__file__))
subs = os.path.join(here, '..', '..', 'port', 'subtitles')

mat = {}
for line in open(os.path.join(here, 'mat.tsv'), encoding='utf-8'):
    if line.startswith('#') or not line.strip():
        continue
    wid, text = line.rstrip('\n').split('\t')
    mat[wid] = text

out, used = [], set()
for line in open(os.path.join(subs, 'ru.tsv'), encoding='utf-8'):
    if line.startswith('#'):
        out.append(line.replace('Subtitles (ru)', 'Subtitles (ru_mat, the swearing kept)', 1))
        continue
    fields = line.rstrip('\n').split('\t')
    if fields[0] in mat:
        old, new = fields[-1], mat[fields[0]]
        if re.findall(r'\[[\d.]+\]', old) != re.findall(r'\[[\d.]+\]', new):
            sys.exit('%s: the parts\' times differ from ru.tsv' % fields[0])
        fields[-1] = new
        used.add(fields[0])
    out.append('\t'.join(fields) + '\n')

missing = sorted(set(mat) - used)
if missing:
    sys.exit('not in ru.tsv: ' + ' '.join(missing))
with open(os.path.join(subs, 'ru_mat.tsv'), 'w', encoding='utf-8', newline='\n') as fp:
    fp.writelines(out)
print('ru_mat.tsv: %d lines changed' % len(used))
