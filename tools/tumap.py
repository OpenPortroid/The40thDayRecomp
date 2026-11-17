r"""Guest addresses of the disc executable moved to the title update's executable.

  python tools/tumap.py build                    align the two images, write work\tumap.pkl
  python tools/tumap.py map ADDR [ADDR...]       where an address went (and how it was found)
  python tools/tumap.py apply [--write] PATH...  rewrite sub_8XXXXXXX / 0x8XXXXXXX in files or folders
  python tools/tumap.py diff ADDR                instructions of a changed function, old and new
  python tools/tumap.py layout                   field offsets that changed in functions otherwise the same

Images: tools\image_base.bin and tools\image_tu3.bin (tools\xexpatch.py default.xex default.xexp
tools\image_tu3.bin tools\image_base.bin), memory images at 0x82000000.

How an address is moved:
  code   - by the function it is in (.pdata lists of both images aligned by the functions' code
           with relocated fields and outside branch targets masked) when the update has the
           function unchanged; code between .pdata functions (leaf functions) with its neighbours;
           else by a unique match of the instructions around it;
  data   - by the code that refers to it: the lis / low part pairs of the matching instructions
           of unchanged functions give the old and the new address (the images keep no relocation
           table, the pairs are found by following the lis registers); an
           address nothing refers to moves with its nearest neighbours when both moved alike.
"""
import bisect
import collections
import difflib
import hashlib
import os
import pickle
import re
import struct
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
BASE = 0x82000000
CACHE = os.path.join(ROOT, 'work', 'tumap.pkl')


class Image:
    def __init__(self, path):
        self.d = open(path, 'rb').read()
        d = self.d
        pe = struct.unpack_from('<I', d, 0x3C)[0]
        count = struct.unpack_from('<H', d, pe + 6)[0]
        o = pe + 24 + struct.unpack_from('<H', d, pe + 20)[0]
        self.sections = {}
        for _ in range(count):
            name = d[o:o + 8].rstrip(b'\0').decode()
            vsize, va = struct.unpack_from('<II', d, o + 8)
            self.sections[name] = (BASE + va, vsize)
            o += 40
        self.text = self.sections['.text']
        self.words = np.frombuffer(d, dtype='>u4', count=len(d) // 4).astype(np.uint32)
        self._pdata()
        self._reloc()
        self._normalize()

    def u32(self, a):
        return int(self.words[(a - BASE) >> 2])

    def section_of(self, a):
        for name, (va, size) in self.sections.items():
            if va <= a < va + size:
                return name
        return None

    def _pdata(self):
        va, size = self.sections['.pdata']
        t = np.frombuffer(self.d, dtype='>u4', count=size // 4, offset=va - BASE).reshape(-1, 2)
        t = t[t[:, 0] != 0]
        self.starts = [int(x) for x in t[:, 0]]
        self.sizes = [int((x >> 8) & 0x3FFFFF) * 4 for x in t[:, 1]]

    def _reloc(self):
        """The image has no relocation table left (.reloc is not kept), so the address constants are
        found in the code: a lis and the D-form instructions that use its register as the base before
        the register is written again. reloc16: instruction -> 4 (lis) or 2 (low part);
        low_target: low-part instruction -> (address built, how far back its lis is)."""
        self.reloc16, self.low_target = {}, {}
        t0, tn = self.text
        words = self.words[(t0 - BASE) >> 2:(t0 - BASE + tn) >> 2].tolist()
        starts = set(self.starts)
        hi = {}
        addr = t0
        for w in words:
            if addr in starts:
                hi = {}
            op = w >> 26
            if op == 15 and not (w >> 16) & 31:
                hi[(w >> 21) & 31] = (w & 0xFFFF, addr)
                self.reloc16[addr] = 4
            elif op == 18 or op == 16 or op == 19:
                if w & 1:  # a call: the volatile registers are gone
                    hi = {r: v for r, v in hi.items() if r > 12}
            elif hi:
                if op == 24:  # ori rA, rS, imm
                    v = hi.get((w >> 21) & 31)
                    if v:
                        self.reloc16[addr] = 2
                        self.low_target[addr] = ((v[0] << 16) | (w & 0xFFFF), addr - v[1])
                    hi.pop((w >> 16) & 31, None)
                elif op == 14 or 32 <= op <= 55 or op == 58 or op == 62:
                    v = hi.get((w >> 16) & 31) if (w >> 16) & 31 else None
                    if v:
                        lo = w & (0xFFFC if op in (58, 62) else 0xFFFF)
                        if lo & 0x8000:
                            lo -= 0x10000
                        self.reloc16[addr] = 2
                        self.low_target[addr] = (((v[0] << 16) + lo) & 0xFFFFFFFF, addr - v[1])
                    if op == 14 or op < 36 or 40 <= op <= 43 or op == 46 or op == 58:
                        hi.pop((w >> 21) & 31, None)  # the loaded / computed register
                    if op in (33, 35, 37, 39, 41, 43, 45, 49, 51, 53, 55):
                        hi.pop((w >> 16) & 31, None)  # update forms write the base
                elif op == 31 or 20 <= op <= 29:
                    hi.pop((w >> 16) & 31, None)
                    hi.pop((w >> 21) & 31, None)
                elif op in (7, 8, 12, 13, 15):
                    hi.pop((w >> 21) & 31, None)
            addr += 4

    def _normalize(self):
        """Words with what moves at link time masked: relocated 16-bit fields; branch targets (b / bl)."""
        w = self.words.copy()
        idx = np.fromiter(((a - BASE) >> 2 for a in self.reloc16), dtype=np.int64, count=len(self.reloc16))
        idx = idx[idx < len(w)]
        w[idx] &= 0xFFFF0000
        self.norm_keep_b = w.copy()          # branches as they are (masked per function later)
        op18 = (w >> 26) == 18
        w[op18] &= 0xFC000003
        self.norm = w
        self.norm_bytes = w.astype('>u4').tobytes()

    def chunk_hash(self, start, size):
        """Hash of [start, start+size) with relocations masked and branches leaving it masked."""
        i, n = (start - BASE) >> 2, size >> 2
        w = self.norm_keep_b[i:i + n].copy()
        op18 = np.nonzero((w >> 26) == 18)[0]
        for k in op18:
            x = int(w[k])
            li = x & 0x03FFFFFC
            if li & 0x02000000:
                li -= 0x04000000
            target = li if x & 2 else start + int(k) * 4 + li
            if not (start <= target < start + size):
                w[k] = x & 0xFC000003
        return hashlib.md5(w.tobytes()).digest()[:10]

    def shape_hash(self, start, size):
        """As chunk_hash, with every 16-bit immediate of D-form instructions masked too (field offsets)."""
        i, n = (start - BASE) >> 2, size >> 2
        w = self.norm[i:i + n].copy()
        op = w >> 26
        dform = ((op >= 32) & (op <= 55)) | (op == 14) | (op == 58) | (op == 62) | (op == 10) | (op == 11)
        w[dform] &= 0xFFFF0000
        return hashlib.md5(w.tobytes()).digest()[:10]


def build(base_path, tu_path):
    a, b = Image(base_path), Image(tu_path)
    print('functions (.pdata): %d -> %d' % (len(a.starts), len(b.starts)))
    ha = [a.chunk_hash(s, n) for s, n in zip(a.starts, a.sizes)]
    hb = [b.chunk_hash(s, n) for s, n in zip(b.starts, b.sizes)]
    blocks = difflib.SequenceMatcher(None, ha, hb, autojunk=False).get_matching_blocks()
    fmap = {}
    for i, j, n in blocks:
        for k in range(n):
            fmap[i + k] = j + k
    print('unchanged functions, in order: %d' % len(fmap))

    # Functions left over: the same code elsewhere (moved), when the hash is unique on both sides.
    left_a = [i for i in range(len(ha)) if i not in fmap]
    used_b = set(fmap.values())
    left_b = [j for j in range(len(hb)) if j not in used_b]
    ca, cb = collections.Counter(ha[i] for i in left_a), collections.Counter(hb[j] for j in left_b)
    where_b = {hb[j]: j for j in left_b}
    moved = 0
    for i in left_a:
        h = ha[i]
        if ca[h] == 1 and cb.get(h) == 1 and a.sizes[i] >= 128:
            fmap[i] = where_b[h]
            moved += 1
    print('unchanged functions, moved: %d' % moved)

    # Changed functions: paired by place when a run of unmatched functions between two matched ones
    # has the same length on both sides, or by shape (same code but for field offsets).
    used_b = set(fmap.values())
    changed = {}
    prev_i, prev_j = -1, -1
    for i, j, n in list(blocks):
        gap_a = [x for x in range(prev_i + 1, i) if x not in fmap]
        gap_b = [y for y in range(prev_j + 1, j) if y not in used_b]
        if gap_a and gap_b:
            sa = [a.shape_hash(a.starts[x], a.sizes[x]) for x in gap_a]
            sb = [b.shape_hash(b.starts[y], b.sizes[y]) for y in gap_b]
            for x, y, m in difflib.SequenceMatcher(None, sa, sb, autojunk=False).get_matching_blocks():
                for k in range(m):
                    changed[gap_a[x + k]] = (gap_b[y + k], 'shape')
            if len(gap_a) == len(gap_b):
                for x, y in zip(gap_a, gap_b):
                    changed.setdefault(x, (y, 'place'))
        prev_i, prev_j = i + n - 1, j + n - 1
    print('changed functions paired: %d by shape, %d by place; %d not paired' % (
        sum(1 for v in changed.values() if v[1] == 'shape'), sum(1 for v in changed.values() if v[1] == 'place'),
        len(ha) - len(fmap) - len(changed)))

    # Data: old and new targets of the relocated low-part instructions of unchanged functions.
    votes = collections.defaultdict(collections.Counter)
    for q in sorted(a.low_target):
        i = bisect.bisect_right(a.starts, q) - 1
        if i < 0 or q >= a.starts[i] + a.sizes[i] or i not in fmap:
            continue
        q2 = b.starts[fmap[i]] + (q - a.starts[i])
        if q2 not in b.low_target:
            continue
        (t1, p1), (t2, p2) = a.low_target[q], b.low_target[q2]
        if p1 != p2:
            continue
        votes[t1][t2] += 1
    dmap, conflicts = {}, 0
    for t1, c in votes.items():
        (best, n), = c.most_common(1)
        if len(c) > 1 and n < sum(c.values()) * 0.9:
            conflicts += 1
            continue
        dmap[t1] = best
    print('data addresses from code references: %d (%d ambiguous dropped)' % (len(dmap), conflicts))

    # Calls: the bl at the same place of an unchanged function calls the same function.
    cvotes = collections.defaultdict(collections.Counter)
    ia = np.array(sorted(fmap), dtype=np.int64)
    for i in ia.tolist():
        j = fmap[i]
        s1, s2, n = a.starts[i], b.starts[j], a.sizes[i] >> 2
        w1 = a.words[(s1 - BASE) >> 2:((s1 - BASE) >> 2) + n]
        for k in np.nonzero((w1 & 0xFC000003) == 0x48000001)[0].tolist():
            x, y = int(w1[k]), b.u32(s2 + k * 4)
            if (y & 0xFC000003) != 0x48000001:
                continue
            l1, l2 = x & 0x03FFFFFC, y & 0x03FFFFFC
            if l1 & 0x02000000:
                l1 -= 0x04000000
            if l2 & 0x02000000:
                l2 -= 0x04000000
            cvotes[s1 + k * 4 + l1][s2 + k * 4 + l2] += 1
    cmap = {}
    for t1, c in cvotes.items():
        (best, n), = c.most_common(1)
        if n >= sum(c.values()) * 0.9:
            cmap[t1] = (best, n)
    print('functions by the calls of unchanged functions: %d' % len(cmap))

    state = {
        'cmap': cmap,
        'a_starts': a.starts, 'a_sizes': a.sizes, 'b_starts': b.starts, 'b_sizes': b.sizes,
        'fmap': fmap, 'changed': changed, 'dmap': dmap,
        'paths': (base_path, tu_path),
    }
    os.makedirs(os.path.dirname(CACHE), exist_ok=True)
    pickle.dump(state, open(CACHE, 'wb'))
    return state


class Mapper:
    def __init__(self):
        if not os.path.exists(CACHE):
            sys.exit('no %s: python tools/tumap.py build' % CACHE)
        s = pickle.load(open(CACHE, 'rb'))
        self.__dict__.update(s)
        self.a, self.b = Image(self.paths[0]), Image(self.paths[1])
        self.dkeys = sorted(self.dmap)
        self.b_of_start = {self.a_starts[i]: self.b_starts[j] for i, j in self.fmap.items()}

    def function(self, addr):
        i = bisect.bisect_right(self.a_starts, addr) - 1
        if i >= 0 and addr < self.a_starts[i] + self.a_sizes[i]:
            return i
        return None

    def window(self, addr):
        """Unique match of the instructions at addr (relocations and branch targets masked)."""
        a, b = self.a, self.b
        t0, tn = a.text
        b0, bn = b.text
        for before, after in ((0, 24), (0, 16), (8, 16), (16, 16), (0, 10), (6, 10), (12, 8), (24, 4), (0, 6), (4, 6)):
            s, e = addr - before * 4, addr + after * 4
            if s < t0 or e > t0 + tn:
                continue
            pat = a.norm_bytes[s - BASE:e - BASE]
            found, at = [], b0 - BASE
            while True:
                at = b.norm_bytes.find(pat, at, b0 - BASE + bn)
                if at < 0:
                    break
                if at % 4 == 0:
                    found.append(at)
                    if len(found) > 1:
                        break
                at += 1
            if len(found) == 1:
                return BASE + found[0] + before * 4, 'code match (%d+%d instructions)' % (before, after)
        return None, None

    def code(self, addr):
        i = self.function(addr)
        if i is not None:
            if i in self.fmap:
                return self.b_starts[self.fmap[i]] + addr - self.a_starts[i], 'unchanged function'
            if addr in self.cmap:
                return self.cmap[addr][0], 'CHANGED function (by %d calls of unchanged functions)' % self.cmap[addr][1]
            if addr == self.a_starts[i] and i in self.changed:
                j, how = self.changed[i]
                return self.b_starts[j], 'CHANGED function (paired by %s, WEAK)' % how
            new, how = self.window(addr)
            if new:
                return new, 'in a changed function: ' + how
            return None, 'in changed function %08X' % self.a_starts[i]
        if addr in self.cmap:
            return self.cmap[addr][0], 'by %d calls of unchanged functions' % self.cmap[addr][1]
        # Between .pdata functions: with the neighbours when the gap is the same on both sides.
        k = bisect.bisect_right(self.a_starts, addr) - 1
        if 0 <= k < len(self.a_starts) - 1 and k in self.fmap and (k + 1) in self.fmap \
                and self.fmap[k + 1] == self.fmap[k] + 1:
            j = self.fmap[k]
            ga, gb = self.a_starts[k] + self.a_sizes[k], self.b_starts[j] + self.b_sizes[j]
            na, nb = self.a_starts[k + 1] - ga, self.b_starts[j + 1] - gb
            if na == nb and self.a.chunk_hash(ga, na) == self.b.chunk_hash(gb, nb):
                return gb + addr - ga, 'between unchanged functions'
        new, how = self.window(addr)
        if new:
            return new, how
        return None, 'code outside .pdata functions, no unique match'

    def data(self, addr):
        if addr in self.dmap:
            return self.dmap[addr], 'data: code references'
        k = bisect.bisect_left(self.dkeys, addr)
        lo = self.dkeys[k - 1] if k > 0 else None
        hi = self.dkeys[k] if k < len(self.dkeys) else None
        if lo is not None and hi is not None:
            dl, dh = self.dmap[lo] - lo, self.dmap[hi] - hi
            if dl == dh and hi - lo <= 0x4000 and self.a.section_of(lo) == self.a.section_of(addr) == self.a.section_of(hi):
                return addr + dl, 'data: with its neighbours %08X / %08X' % (lo, hi)
        if lo is not None and addr - lo <= 0x400 and self.a.section_of(lo) == self.a.section_of(addr):
            return addr + self.dmap[lo] - lo, 'data: GUESS, offset from %08X' % lo
        return None, 'data: nothing refers to it'

    def map(self, addr):
        sec = self.a.section_of(addr)
        if sec is None:
            return None, 'outside the image'
        if sec == '.text':
            return self.code(addr)
        if sec in ('BINK', 'BINKCONS', 'BINKBSS', 'BINKDATA', '.tls', '.XBMOVIE', '.idata', '.edata', '.XBLD'):
            # Whole sections that moved without a change (checked at build: same size).
            new = self.data(addr)
            if new[0]:
                return new
            av, an = self.a.sections[sec]
            bv, bn = self.b.sections[sec]
            if an == bn:
                return addr - av + bv, 'section %s moved as a whole' % sec
            return None, 'section %s changed' % sec
        return self.data(addr)


TOKEN = re.compile(r'(?<![0-9A-Za-z])(sub_|loc_|0x|data@|@)(8[23][0-9A-Fa-f]{6})(?![0-9A-Fa-f])')


def apply(paths, write):
    m = Mapper()
    files = []
    for p in paths:
        if os.path.isdir(p):
            for dp, dn, fn in os.walk(p):
                files += [os.path.join(dp, f) for f in fn if f.endswith(
                    ('.cpp', '.h', '.inc', '.toml', '.py', '.md', '.txt', '.json', '.script', '.route'))]
        else:
            files.append(p)
    cache, failed, total, weak = {}, [], 0, []
    for path in sorted(files):
        try:
            text = open(path, encoding='utf-8', newline='').read()
        except (UnicodeDecodeError, OSError):
            continue
        count = [0]

        def repl(match):
            addr = int(match.group(2), 16)
            if m.a.section_of(addr) is None or addr == BASE:
                return match.group(0)
            if addr not in cache:
                cache[addr] = m.map(addr)
            new, how = cache[addr]
            line = text.count('\n', 0, match.start()) + 1
            if new is None:
                failed.append((path, line, addr, how))
                return match.group(0)
            if 'CHANGED' in how or 'GUESS' in how or 'in a changed function' in how:
                weak.append((path, line, addr, new, how))
            count[0] += 1
            digits = match.group(2)
            out = '%08X' % new
            if digits != digits.upper():
                out = out.lower()
            return match.group(1) + out
        new_text = TOKEN.sub(repl, text)
        total += count[0]
        if count[0]:
            print('%5d  %s' % (count[0], os.path.relpath(path, ROOT)))
            if write and new_text != text:
                open(path, 'w', encoding='utf-8', newline='').write(new_text)
    print('%d addresses%s' % (total, '' if write else ' (dry run: --write to change the files)'))
    if weak:
        print('\nTO REVIEW (the function changed in the update, or a guess):')
        seen = collections.defaultdict(list)
        for path, line, addr, new, how in weak:
            seen[(addr, new, how)].append('%s:%d' % (os.path.basename(path), line))
        for (addr, new, how), places in sorted(seen.items()):
            print('  %08X -> %08X  %s  [%s]' % (addr, new, how, ' '.join(places[:4])))
    if failed:
        print('\nNOT MOVED:')
        seen = collections.defaultdict(list)
        for path, line, addr, how in failed:
            seen[(addr, how)].append('%s:%d' % (os.path.basename(path), line))
        for (addr, how), places in sorted(seen.items()):
            print('  %08X  %s  [%s]' % (addr, how, ' '.join(places[:4])))


def disasm_words(img, start, size):
    return [img.u32(start + k) for k in range(0, size, 4)]


def diff(addr):
    m = Mapper()
    i = m.function(addr)
    if i is None:
        sys.exit('%08X is in no .pdata function' % addr)
    if i in m.fmap:
        j, how = m.fmap[i], 'unchanged'
    elif m.a_starts[i] in m.cmap and m.cmap[m.a_starts[i]][0] in m.b_starts:
        j, how = m.b_starts.index(m.cmap[m.a_starts[i]][0]), 'calls'
    elif i in m.changed:
        j, how = m.changed[i]
    else:
        sys.exit('function %08X has no pair in the update' % m.a_starts[i])
    sa, na, sb, nb = m.a_starts[i], m.a_sizes[i], m.b_starts[j], m.b_sizes[j]
    print('%08X (%d instructions) -> %08X (%d instructions), %s' % (sa, na // 4, sb, nb // 4, how))
    wa = [int(x) for x in m.a.norm[(sa - BASE) >> 2:(sa - BASE + na) >> 2]]
    wb = [int(x) for x in m.b.norm[(sb - BASE) >> 2:(sb - BASE + nb) >> 2]]
    for tag, i1, i2, j1, j2 in difflib.SequenceMatcher(None, wa, wb, autojunk=False).get_opcodes():
        if tag == 'equal':
            print('  = %08X..%08X -> %08X..%08X (%d)' % (sa + i1 * 4, sa + i2 * 4, sb + j1 * 4, sb + j2 * 4, i2 - i1))
            continue
        for k in range(i1, i2):
            print('  - %08X  %08X' % (sa + k * 4, m.a.u32(sa + k * 4)))
        for k in range(j1, j2):
            print('  + %08X  %08X' % (sb + k * 4, m.b.u32(sb + k * 4)))


def layout():
    """Immediates that differ between functions paired by shape: field offsets that moved."""
    m = Mapper()
    stats = collections.Counter()
    for i, (j, how) in sorted(m.changed.items()):
        if how != 'shape' or m.a_sizes[i] != m.b_sizes[j]:
            continue
        sa, sb = m.a_starts[i], m.b_starts[j]
        for k in range(0, m.a_sizes[i], 4):
            x, y = m.a.u32(sa + k), m.b.u32(sb + k)
            if x != y and (sa + k) not in m.a.reloc16 and (x >> 26) != 18 and (x >> 16) == (y >> 16):
                stats[(x & 0xFFFF, y & 0xFFFF)] += 1
    for (x, y), n in stats.most_common():
        print('%6d  +%d (0x%X) -> +%d (0x%X)  [%+d]' % (n, x, x, y, y, y - x))


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    cmd = sys.argv[1]
    if cmd == 'build':
        base = sys.argv[2] if len(sys.argv) > 2 else os.path.join(HERE, 'image_base.bin')
        tu = sys.argv[3] if len(sys.argv) > 3 else os.path.join(HERE, 'image_tu3.bin')
        build(base, tu)
    elif cmd == 'map':
        m = Mapper()
        for arg in sys.argv[2:]:
            addr = int(arg.replace('sub_', ''), 16)
            new, how = m.map(addr)
            print('%08X -> %s  (%s)' % (addr, '%08X' % new if new else '????????', how))
    elif cmd == 'apply':
        args = sys.argv[2:]
        write = '--write' in args
        apply([x for x in args if x != '--write'], write)
    elif cmd == 'diff':
        diff(int(sys.argv[2].replace('sub_', ''), 16))
    elif cmd == 'layout':
        layout()
    else:
        sys.exit(__doc__)


if __name__ == '__main__':
    main()
