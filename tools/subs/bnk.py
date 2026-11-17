"""Wwise sound bank reader for the Xbox 360 banks (big-endian, bank version 44)."""
import struct


def chunks(data):
    pos = 0
    while pos + 8 <= len(data):
        tag = data[pos:pos + 4].decode('latin-1')
        size = struct.unpack_from('>I', data, pos + 4)[0]
        yield tag, data[pos + 8:pos + 8 + size]
        pos += 8 + size


def media(data):
    """{wem id: bytes} from DIDX + DATA."""
    ch = dict(chunks(data))
    out = {}
    if 'DIDX' not in ch:
        return out
    didx, blob = ch['DIDX'], ch.get('DATA', b'')
    for i in range(0, len(didx), 12):
        wid, off, size = struct.unpack_from('>III', didx, i)
        out[wid] = blob[off:off + size]
    return out


def hirc(data):
    """[(type, id, body)] from HIRC."""
    ch = dict(chunks(data))
    h = ch.get('HIRC')
    if not h:
        return []
    n = struct.unpack_from('>I', h, 0)[0]
    pos, out = 4, []
    for _ in range(n):
        t, size, oid = struct.unpack_from('>III', h, pos)  # v44: the type is a u32
        out.append((t, oid, h[pos + 12:pos + 8 + size]))
        pos += 8 + size
    return out


def stream_file(data):
    """{wem id: bytes} from a .stm stream package: the count at 0x10, then entries of 32 bytes
    (id, 0, 0, size, start in 1 KB blocks, 1, 0, a 4-byte tag)."""
    n = struct.unpack_from('>I', data, 0x10)[0]
    out = {}
    for i in range(n):
        wid, _, _, size, block = struct.unpack_from('>IIIII', data, 0x14 + i * 32)
        out[wid] = data[block * 1024:block * 1024 + size]
    return out
