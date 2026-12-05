"""Fill the key and length columns of port\subtitles\<language>.tsv from the extracted .wem.

usage: python -I tools/subs/table.py <wem dir> <wav dir> port/subtitles/en.tsv [port/subtitles/ru.tsv ...]
Rows: wem id TAB key TAB seconds TAB text. The key is what subtitles.cpp computes at run
time from the media the sound engine parses: FNV-1a 64 of the first 4096 bytes of the .wem
(all of it when shorter). Rows whose text is empty are dropped.
"""
import os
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


wem_dir, wav_dir = sys.argv[1:3]
for table in sys.argv[3:]:
    rows = []
    for line in open(table, encoding='utf-8'):
        line = line.rstrip('\n')
        if not line or line.startswith('#'):
            rows.append(line)
            continue
        wem, keys, _, text = line.split('\t', 3)
        if wem.endswith('.bik'):
            rows.append(line)
            continue
        if not text.strip():
            continue
        primary = '%016x' % key(os.path.join(wem_dir, wem + '.wem'))
        if '|' in keys:
            primary = '|'.join(dict.fromkeys([primary, *keys.split('|')]))
        rows.append('%s\t%s\t%.2f\t%s' % (wem, primary, seconds(os.path.join(wav_dir, wem + '.wav')), text.strip()))
    with open(table, 'w', encoding='utf-8', newline='\n') as fp:
        fp.write('\n'.join(rows) + '\n')
    print(table, sum(1 for r in rows if r and not r.startswith('#')))
