"""Second look at doubtful lines: the spoken language, and a more careful transcription.

usage: py -3.13 -P tools/subs/recheck.py <wav dir> <out .tsv> <wem id or @file of ids> ...
Columns: wem, language, its probability, English probability, text (beam 10, with a prompt
of the game's names). Lines in Chinese are left out of the subtitles; the text is a second
opinion for the proofreading.
"""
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

PROMPT = ('Army of Two: The 40th Day. Salem, Rios, Tice, Alice Murray, Jonah, Brezhnev, Wu, Chin, '
          'Chan, Wilcox, mercs, frag, MMG, RPG, Gatling, Shanghai.')


def load(path):
    with wave.open(path) as w:
        return np.frombuffer(w.readframes(w.getnframes()), np.int16).astype(np.float32) / 32768


wav_dir, out = sys.argv[1:3]
ids = []
for a in sys.argv[3:]:
    ids += [l.strip() for l in open(a[1:])] if a.startswith('@') else [a]
done = set()
if os.path.exists(out):
    done = {l.split('\t', 1)[0] for l in open(out, encoding='utf-8')}
model = WhisperModel('large-v3', device='cuda', compute_type='float16')
with open(out, 'a', encoding='utf-8', newline='\n') as fp:
    for wem in dict.fromkeys(i for i in ids if i and i not in done):
        audio = load(os.path.join(wav_dir, wem + '.wav'))
        lang, prob, probs = model.detect_language(audio)
        en = dict(probs).get('en', 0.0)
        segs, _ = model.transcribe(audio, language='en', beam_size=10, initial_prompt=PROMPT,
                                   condition_on_previous_text=False)
        text = ' '.join(s.text.strip() for s in segs).replace('\t', ' ')
        fp.write('%s\t%s\t%.2f\t%.2f\t%s\n' % (wem, lang, prob, en, text))
        fp.flush()
