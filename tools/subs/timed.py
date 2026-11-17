"""Whisper with word times, for the long lines and the movies (faster-whisper, CUDA, large-v3).

usage: py -3.13 -P tools/subs/timed.py <out .json> <wav> [<wav> ...]
       py -3.13 -P tools/subs/timed.py <out .json> --longer <seconds> <wav dir>
Writes {name: [{"start", "end", "text", "words": [[start, end, word], ...]}, ...]}; resumable.
"""
import json
import os
import sys
import wave

import numpy as np
import nvidia.cublas
import nvidia.cudnn

for pkg in (nvidia.cublas, nvidia.cudnn):
    for p in pkg.__path__:
        os.add_dll_directory(os.path.join(p, 'bin'))
        os.environ['PATH'] = os.path.join(p, 'bin') + os.pathsep + os.environ['PATH']

from faster_whisper import WhisperModel


def load(path):
    with wave.open(path) as w:
        return np.frombuffer(w.readframes(w.getnframes()), np.int16).astype(np.float32) / 32768, \
            w.getnframes() / w.getframerate()


out = sys.argv[1]
if sys.argv[2] == '--longer':
    limit, folder = float(sys.argv[3]), sys.argv[4]
    paths = []
    for f in sorted(os.listdir(folder)):
        if f.endswith('.wav'):
            with wave.open(os.path.join(folder, f)) as w:
                if w.getnframes() / w.getframerate() > limit:
                    paths.append(os.path.join(folder, f))
else:
    paths = sys.argv[2:]

result = json.load(open(out, encoding='utf-8')) if os.path.exists(out) else {}
model = WhisperModel('large-v3', device='cuda', compute_type='float16')
for i, path in enumerate(paths):
    name = os.path.basename(path)[:-4]
    if name in result:
        continue
    audio, _ = load(path)
    segs, _ = model.transcribe(audio, language='en', beam_size=5, word_timestamps=True,
                               condition_on_previous_text=False)
    result[name] = [{'start': round(s.start, 2), 'end': round(s.end, 2), 'text': s.text.strip(),
                     'words': [[round(w.start, 2), round(w.end, 2), w.word] for w in (s.words or [])]}
                    for s in segs]
    json.dump(result, open(out, 'w', encoding='utf-8'), ensure_ascii=False, indent=0)
    print(i, len(paths), name, ' | '.join(s['text'] for s in result[name])[:150], flush=True)
