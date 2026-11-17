"""Write port\\subtitles\\en.tsv and ru.tsv from the proofread lines.

usage: python -I tools/subs/build.py <work dir> <out dir>
<work dir>/master/*.tsv: wem TAB English TAB Russian, the parts of a long line split by " | "
(both languages, the same number of parts); master/drop.txt: wem ids left out.
<work dir>/timed.json (tools/subs/timed.py): Whisper's word times of the long lines, which time
the parts; without it the parts share the line's length by their length in letters.
<work dir>/wem, wav: the extracted lines (the key and the length of each row).
<work dir>/master/movies.tsv: movie.bik TAB start TAB end TAB English TAB Russian (seconds).
The rows (subtitles.cpp): wem, key, seconds, text with "[seconds]" before each later part;
a movie's: name.bik, start, end, text.
"""
import glob
import json
import os
import re
import struct
import sys
import wave


def key(path):
    data = open(path, 'rb').read()
    n = min(struct.unpack_from('>I', data, 4)[0] + 8, 4096, len(data))
    h = 0xCBF29CE484222325
    for b in data[:n]:
        h = ((h ^ b) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return h


def seconds(path):
    with wave.open(path) as w:
        return w.getnframes() / w.getframerate()


def words(text):
    return re.findall(r"[a-z0-9']+", text.lower())


def part_starts(parts, length, timed):
    """Start time of each English part."""
    if timed:
        heard = [(w[0], words(w[2])) for seg in timed for w in seg['words']]
        heard = [(t, w[0]) for t, w in heard if w]
    if not timed or not heard:
        total = sum(len(p) for p in parts)
        starts, at = [], 0
        for p in parts:
            starts.append(length * at / total)
            at += len(p)
        return starts
    ours = [words(p) for p in parts]
    total = sum(len(w) for w in ours)
    starts, before = [], 0
    for w in ours:
        guess = round(before / max(total, 1) * len(heard))
        best = min(guess, len(heard) - 1)
        # The part's first word near where it should be.
        for d in range(0, 6):
            hit = [i for i in (guess - d, guess + d) if 0 <= i < len(heard) and w and heard[i][1] == w[0]]
            if hit:
                best = hit[0]
                break
        starts.append(heard[best][0])
        before += len(w)
    starts[0] = 0.0
    for i in range(1, len(starts)):
        starts[i] = max(starts[i], starts[i - 1] + 0.5)
    return starts


work, out = sys.argv[1:3]
drop = set()
if os.path.exists(os.path.join(work, 'master', 'drop.txt')):
    drop = {l.strip() for l in open(os.path.join(work, 'master', 'drop.txt')) if l.strip()}
timed = {}
if os.path.exists(os.path.join(work, 'timed.json')):
    timed = json.load(open(os.path.join(work, 'timed.json'), encoding='utf-8'))

rows = {}
movies = []
movie_path = os.path.join(work, 'master', 'movies.tsv')
if os.path.exists(movie_path):
    for line in open(movie_path, encoding='utf-8'):
        line = line.rstrip('\n')
        if line and not line.startswith('#'):
            movies.append(line.split('\t'))
for path in sorted(glob.glob(os.path.join(work, 'master', '*.tsv'))):
    if path == movie_path:
        continue
    for n, line in enumerate(open(path, encoding='utf-8'), 1):
        line = line.rstrip('\n')
        if not line or line.startswith('#'):
            continue
        wem, en, ru = line.split('\t')
        if wem in drop:
            continue
        en_parts, ru_parts = [p.strip() for p in en.split(' | ')], [p.strip() for p in ru.split(' | ')]
        if len(en_parts) != len(ru_parts):
            sys.exit('%s:%d: %s has %d English and %d Russian parts' % (path, n, wem, len(en_parts),
                                                                         len(ru_parts)))
        rows[wem] = (en_parts, ru_parts)

os.makedirs(out, exist_ok=True)
files = {lang: open(os.path.join(out, lang + '.tsv'), 'w', encoding='utf-8', newline='\n')
         for lang in ('en', 'ru')}
for lang, fp in files.items():
    fp.write('# Subtitles (%s) for the voice lines: wem id, key, seconds, text; "[s]" starts a later part.\n'
             '# Made by tools\\subs (Whisper, proofread); subtitles.cpp reads it.\n' % lang)
for wem in sorted(rows):
    en_parts, ru_parts = rows[wem]
    wav = os.path.join(work, 'wav', wem + '.wav')
    length = seconds(wav)
    starts = part_starts(en_parts, length, timed.get(wem)) if len(en_parts) > 1 else [0.0]
    k = key(os.path.join(work, 'wem', wem + '.wem'))
    for lang, parts in (('en', en_parts), ('ru', ru_parts)):
        text = ' '.join(p if i == 0 else '[%.1f]%s' % (starts[i], p) for i, p in enumerate(parts))
        files[lang].write('%s\t%016x\t%.2f\t%s\n' % (wem, k, length, text))
for name, start, end, en, ru in movies:
    for lang, text in (('en', en), ('ru', ru)):
        files[lang].write('%s\t%s\t%s\t%s\n' % (name, start, end, text))
print('%d lines, %d movie segments' % (len(rows), len(movies)))
