"""ActionScript 2 of a Scaleform GFX movie (GFxMovieInfo export): a disassembly.

usage: py tools/loc/as2dis.py <pkg.xxx> <export name substring> [out.txt]

DoAction / DoInitAction tags, also those of sprites, one action per line with
its constant pool strings resolved; functions indented by nesting.
"""
import struct, sys, os
sys.path.insert(0, os.path.dirname(__file__))
import ue3pkg, gfx

NAMES = {
    0x04: 'NextFrame', 0x05: 'PrevFrame', 0x06: 'Play', 0x07: 'Stop', 0x0A: 'Add', 0x0B: 'Subtract',
    0x0C: 'Multiply', 0x0D: 'Divide', 0x0E: 'Equals', 0x0F: 'Less', 0x10: 'And', 0x11: 'Or', 0x12: 'Not',
    0x13: 'StringEquals', 0x14: 'StringLength', 0x15: 'StringExtract', 0x17: 'Pop', 0x18: 'ToInteger',
    0x1C: 'GetVariable', 0x1D: 'SetVariable', 0x20: 'SetTarget2', 0x21: 'StringAdd', 0x22: 'GetProperty',
    0x23: 'SetProperty', 0x24: 'CloneSprite', 0x25: 'RemoveSprite', 0x26: 'Trace', 0x27: 'StartDrag',
    0x28: 'EndDrag', 0x29: 'StringLess', 0x2A: 'Throw', 0x2B: 'CastOp', 0x2C: 'ImplementsOp', 0x30: 'RandomNumber',
    0x34: 'GetTime', 0x3A: 'Delete', 0x3B: 'Delete2', 0x3C: 'DefineLocal', 0x3D: 'CallFunction', 0x3E: 'Return',
    0x3F: 'Modulo', 0x40: 'NewObject', 0x41: 'DefineLocal2', 0x42: 'InitArray', 0x43: 'InitObject',
    0x44: 'TypeOf', 0x45: 'TargetPath', 0x46: 'Enumerate', 0x47: 'Add2', 0x48: 'Less2', 0x49: 'Equals2',
    0x4A: 'ToNumber', 0x4B: 'ToString', 0x4C: 'PushDuplicate', 0x4D: 'StackSwap', 0x4E: 'GetMember',
    0x4F: 'SetMember', 0x50: 'Increment', 0x51: 'Decrement', 0x52: 'CallMethod', 0x53: 'NewMethod',
    0x54: 'InstanceOf', 0x55: 'Enumerate2', 0x60: 'BitAnd', 0x61: 'BitOr', 0x62: 'BitXor', 0x63: 'BitLShift',
    0x64: 'BitRShift', 0x65: 'BitURShift', 0x66: 'StrictEquals', 0x67: 'Greater', 0x68: 'StringGreater',
    0x69: 'Extends', 0x81: 'GotoFrame', 0x83: 'GetURL', 0x87: 'StoreRegister', 0x88: 'ConstantPool',
    0x8A: 'WaitForFrame', 0x8B: 'SetTarget', 0x8C: 'GoToLabel', 0x8D: 'WaitForFrame2', 0x8E: 'DefineFunction2',
    0x8F: 'Try', 0x94: 'With', 0x96: 'Push', 0x99: 'Jump', 0x9A: 'GetURL2', 0x9B: 'DefineFunction', 0x9D: 'If',
    0x9E: 'Call', 0x9F: 'GotoFrame2',
}


def cstr(d, o):
    e = d.index(b'\0', o)
    return d[o:e].decode('latin1'), e + 1


def disasm(d, start, end, out, depth=0):
    pool = disasm.pool
    o = start
    ends = []
    while o < end:
        while ends and o >= ends[-1]:
            ends.pop(); depth -= 1
            out.append('  ' * depth + '}')
        code = d[o]
        at = o
        o += 1
        ln = 0
        if code >= 0x80:
            ln = struct.unpack_from('<H', d, o)[0]; o += 2
        body = d[o:o + ln]
        name = NAMES.get(code, 'op%02X' % code)
        arg = ''
        if code == 0x88:
            n = struct.unpack_from('<H', body, 0)[0]; p = 2; pool = []
            for _ in range(n):
                s, p = cstr(body, p); pool.append(s)
            disasm.pool = pool
            arg = '%d strings' % n
        elif code == 0x96:
            vals = []; p = 0
            while p < ln:
                t = body[p]; p += 1
                if t == 0: s, p = cstr(body, p); vals.append(repr(s))
                elif t == 1: vals.append(repr(struct.unpack_from('<f', body, p)[0])); p += 4
                elif t == 2: vals.append('null')
                elif t == 3: vals.append('undefined')
                elif t == 4: vals.append('r%d' % body[p]); p += 1
                elif t == 5: vals.append('true' if body[p] else 'false'); p += 1
                elif t == 6:
                    v = struct.unpack_from('<d', body[p + 4:p + 8] + body[p:p + 4])[0]; vals.append(repr(v)); p += 8
                elif t == 7: vals.append(str(struct.unpack_from('<i', body, p)[0])); p += 4
                elif t == 8: i = body[p]; p += 1; vals.append(repr(pool[i]) if i < len(pool) else 'c%d' % i)
                elif t == 9:
                    i = struct.unpack_from('<H', body, p)[0]; p += 2
                    vals.append(repr(pool[i]) if i < len(pool) else 'c%d' % i)
                else: vals.append('?%d' % t); break
            arg = ', '.join(vals)
        elif code in (0x99, 0x9D):
            off = struct.unpack_from('<h', body, 0)[0]; arg = '-> %d' % (o + ln + off)
        elif code == 0x87:
            arg = 'r%d' % body[0]
        elif code == 0x8C:
            arg = cstr(body, 0)[0]
        elif code in (0x8E, 0x9B):
            fname, p = cstr(body, 0)
            n = struct.unpack_from('<H', body, p)[0]; p += 2
            params = []
            if code == 0x8E:
                p += 1 + 2  # register count, flags
                for _ in range(n):
                    reg = body[p]; p += 1; s, p = cstr(body, p); params.append('%s(r%d)' % (s, reg) if reg else s)
            else:
                for _ in range(n):
                    s, p = cstr(body, p); params.append(s)
            size = struct.unpack_from('<H', body, p)[0]
            if not fname and disasm.last_push:
                fname = disasm.last_push.split(', ')[-1].strip("'")
            out.append('%s%d: function %s(%s) {' % ('  ' * depth, at, fname, ', '.join(params)))
            o += ln
            depth += 1
            ends.append(o + size)
            ends.sort(reverse=True)
            continue
        out.append('%s%d: %s %s' % ('  ' * depth, at, name, arg))
        disasm.last_push = arg if code == 0x96 else ''
        o += ln
        if code == 0:
            break
    while ends:
        ends.pop(); depth -= 1
        out.append('  ' * depth + '}')


disasm.pool = []
disasm.last_push = ''


def walk(m, start, end, out, where):
    o = start
    while o + 2 <= end:
        h = struct.unpack_from('<H', m, o)[0]; o += 2
        code, ln = h >> 6, h & 0x3f
        if ln == 0x3f:
            ln = struct.unpack_from('<I', m, o)[0]; o += 4
        if code == 12:
            out.append('== DoAction in %s' % where)
            disasm(m, o, o + ln, out)
        elif code == 59:
            sid = struct.unpack_from('<H', m, o)[0]
            out.append('== DoInitAction sprite %d' % sid)
            disasm(m, o + 2, o + ln, out)
        elif code == 39:
            sid = struct.unpack_from('<H', m, o)[0]
            walk(m, o + 4, o + ln, out, 'sprite %d' % sid)
        elif code == 56:
            n = struct.unpack_from('<H', m, o)[0]; p = o + 2; names = []
            for _ in range(n):
                cid = struct.unpack_from('<H', m, p)[0]; s, p = cstr(m, p + 2); names.append('%d=%s' % (cid, s))
            out.append('== Exports ' + ' '.join(names))
        o += ln
        if code == 0:
            break


if __name__ == '__main__':
    p = ue3pkg.Package(sys.argv[1])
    out = []
    for e in p.exports:
        if p.cls(e) == 'GFxMovieInfo' and sys.argv[2] in e['name']:
            d, at = gfx.movie_bytes(p, e)
            m = d[at:]
            o = 8 + gfx.rect_len(m, 8) + 4
            out.append('#### ' + e['name'])
            walk(m, o, len(m), out, 'root')
    text = '\n'.join(out) + '\n'
    if len(sys.argv) > 3:
        open(sys.argv[3], 'w', encoding='utf-8').write(text)
    else:
        sys.stdout.write(text)
