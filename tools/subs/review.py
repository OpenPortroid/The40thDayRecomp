"""Whisper's lines with their banks, grouped by bank, for proofreading.

usage: python -I tools/subs/review.py work/subs [bank prefix ...]
Columns: wem, seconds, no-speech probability, mean log probability, text.
"""
import collections
import os
import sys

work = sys.argv[1]
prefixes = tuple(sys.argv[2:])
banks = {}
for line in open(os.path.join(work, 'wem_banks.tsv'), encoding='utf-8'):
    wem, owners = line.rstrip('\n').split('\t')
    banks[wem] = os.path.basename(owners.split(';')[0].replace('\\', '/')).rsplit('.', 1)[0]
by_bank = collections.defaultdict(list)
for line in open(os.path.join(work, 'en_raw.tsv'), encoding='utf-8'):
    wem, dur, nsp, lp, text = line.rstrip('\n').split('\t', 4)
    by_bank[banks.get(wem, '?')].append((wem, dur, nsp, lp, text))
for bank in sorted(by_bank):
    if prefixes and not bank.startswith(prefixes):
        continue
    print('## %s (%d)' % (bank, len(by_bank[bank])))
    for row in by_bank[bank]:
        print('\t'.join(row))
