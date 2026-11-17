"""Dump every .wem of the sound banks (and .stm stream packages) and decode them to 16 kHz mono WAV for Whisper.

usage: python -I tools/subs/extract.py <SoundBank/Xenon> <out dir> <vgmstream-cli.exe>
"""
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bnk

root, out, vgm = sys.argv[1:4]
wem_dir, wav_dir = os.path.join(out, 'wem'), os.path.join(out, 'wav')
os.makedirs(wem_dir, exist_ok=True)
os.makedirs(wav_dir, exist_ok=True)

owners = {}
for dirpath, _, files in os.walk(root):
    for f in files:
        if not f.lower().endswith(('.bnk', '.stm')):
            continue
        data = open(os.path.join(dirpath, f), 'rb').read()
        rel = os.path.relpath(os.path.join(dirpath, f), root)
        found = bnk.media(data) if f.lower().endswith('.bnk') else bnk.stream_file(data)
        for wid, blob in found.items():
            path = os.path.join(wem_dir, '%08x.wem' % wid)
            if not os.path.exists(path):
                open(path, 'wb').write(blob)
            owners.setdefault(wid, []).append(rel)

with open(os.path.join(out, 'wem_banks.tsv'), 'w', encoding='utf-8', newline='\n') as fp:
    for wid in sorted(owners):
        fp.write('%08x\t%s\n' % (wid, ';'.join(owners[wid])))


def decode(wid):
    src = os.path.join(wem_dir, '%08x.wem' % wid)
    raw = os.path.join(wav_dir, '%08x.raw.wav' % wid)
    dst = os.path.join(wav_dir, '%08x.wav' % wid)
    if os.path.exists(dst):
        return True
    if subprocess.run([vgm, '-o', raw, src], capture_output=True).returncode:
        return False
    subprocess.run(['ffmpeg', '-v', 'error', '-y', '-i', raw, '-ac', '1', '-ar', '16000', dst])
    os.remove(raw)
    return os.path.exists(dst)


with ThreadPoolExecutor(os.cpu_count()) as ex:
    ok = list(ex.map(decode, sorted(owners)))
print('%d wem, %d decoded, %d failed' % (len(ok), sum(ok), len(ok) - sum(ok)))
