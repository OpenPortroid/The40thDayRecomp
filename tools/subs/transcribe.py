"""Transcribe the decoded voice lines with faster-whisper (CUDA, large-v3).

usage: py -3.13 -P tools/subs/transcribe.py <wav dir> <out .tsv> [limit]
Resumable: lines already in the .tsv are skipped.
"""
import os
import sys
import wave

import numpy as np

import nvidia.cublas
import nvidia.cudnn

# CTranslate2 loads cuBLAS/cuDNN by name; the pip wheels keep them in their own bin folders.
for pkg in (nvidia.cublas, nvidia.cudnn):
    for p in pkg.__path__:
        os.add_dll_directory(os.path.join(p, 'bin'))
        os.environ['PATH'] = os.path.join(p, 'bin') + os.pathsep + os.environ['PATH']

from faster_whisper import WhisperModel

wav_dir, out = sys.argv[1:3]
limit = int(sys.argv[3]) if len(sys.argv) > 3 else None
done = set()
if os.path.exists(out):
    done = {l.split('\t', 1)[0] for l in open(out, encoding='utf-8')}
names = sorted(f[:-4] for f in os.listdir(wav_dir) if f.endswith('.wav') and f[:-4] not in done)[:limit]



def load(path):
    # Our WAVs are 16 kHz mono s16 already; this skips PyAV, whose API moved under faster-whisper.
    with wave.open(path) as w:
        return np.frombuffer(w.readframes(w.getnframes()), np.int16).astype(np.float32) / 32768


model = WhisperModel('large-v3', device='cuda', compute_type='float16')
with open(out, 'a', encoding='utf-8', newline='\n') as fp:
    for i, n in enumerate(names):
        segs, info = model.transcribe(load(os.path.join(wav_dir, n + '.wav')), language='en', beam_size=5,
                                      vad_filter=False, condition_on_previous_text=False)
        segs = list(segs)
        text = ' '.join(s.text.strip() for s in segs).replace('\t', ' ')
        nsp = max((s.no_speech_prob for s in segs), default=1.0)
        lp = min((s.avg_logprob for s in segs), default=-9.0)
        fp.write('%s\t%.2f\t%.2f\t%.2f\t%s\n' % (n, info.duration, nsp, lp, text))
        fp.flush()
        if i % 100 == 0:
            print(i, len(names), n, text, flush=True)
