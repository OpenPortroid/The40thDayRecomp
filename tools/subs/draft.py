"""First cut of the English table from Whisper's output: drops what is not a subtitle.

usage: python -I tools/subs/draft.py work/subs   -> work/subs/en_draft.tsv
Columns: wem, bank, seconds, verdict (keep / check:<why> / drop:<why>), text.
Dropped: silence (and blips under 0.25 s), Chinese, cries and grunts only, Whisper's stock
hallucinations.
Checked: low confidence (often a foreign language heard as English), repetition.
"""
import collections
import os
import re
import sys

INTERJECTIONS = re.compile(
    r"^(?:(?:a+h+|a+r+g+h*|a+h*a+|e+h+|g+a+h+|g+r+|h+a+h*|h+e+h+|h+m+|h+o+|h+u+h+|h+u+n+h+|m+|m+h+m+|"
    r"n+g+h*|o+h+|o+f+|o+o+f+|o+o+h+|o+w+|o+u+c+h+|p+h+e+w+|u+g+h+|u+h+|u+h+-?h+u+h+|u+m+|w+a+h+|w+h+o+a+|"
    r"y+a+h+|b+l+u+h+|a+h+a+|h+a+-h+a+|a+c+k+|e+r+|r+a+h+|y+a+|o+h+-o+h+|w+o+a+h+)[\s,.!?-]*)+$",
    re.I)
HALLUCINATIONS = re.compile(r"thank(s| you) for watching|transcript|subtitles? by|subscribe|©|www\.|\.com",
                            re.I)
CJK = re.compile(r'[぀-ヿ㐀-鿿가-힯]')

work = sys.argv[1]
banks = {}
for line in open(os.path.join(work, 'wem_banks.tsv'), encoding='utf-8'):
    wem, owners = line.rstrip('\n').split('\t')
    banks[wem] = os.path.basename(owners.split(';')[0].replace('\\', '/')).rsplit('.', 1)[0]

rows = []
for line in open(os.path.join(work, 'en_raw.tsv'), encoding='utf-8'):
    wem, dur, nsp, lp, text = line.rstrip('\n').split('\t', 4)
    dur, nsp, lp, text = float(dur), float(nsp), float(lp), text.strip()
    words = re.findall(r"[\w']+", text.lower())
    common = collections.Counter(words).most_common(1)
    if not text or dur < 0.25:
        verdict = 'drop:silence'
    elif CJK.search(text):
        verdict = 'drop:chinese'
    elif HALLUCINATIONS.search(text):
        verdict = 'drop:hallucination'
    elif INTERJECTIONS.match(text):
        verdict = 'drop:cry'
    elif nsp > 0.6 and lp < -0.7:
        verdict = 'drop:noise'
    elif common and common[0][1] >= 5 and common[0][1] * 2 > len(words):
        verdict = 'check:repeats'
    elif lp < -0.6:
        verdict = 'check:unsure'
    else:
        verdict = 'keep'
    rows.append((banks.get(wem, '?'), wem, '%.2f' % dur, verdict, text))

rows.sort()
with open(os.path.join(work, 'en_draft.tsv'), 'w', encoding='utf-8', newline='\n') as fp:
    for bank, wem, dur, verdict, text in rows:
        fp.write('\t'.join((wem, bank, dur, verdict, text)) + '\n')
print(collections.Counter(r[3] for r in rows))
