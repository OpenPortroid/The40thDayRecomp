r"""Apply a title update's delta patch (default.xexp) to the unpacked image of default.xex.

usage: python tools/xexpatch.py <default.xex> <default.xexp> [out image] [base image out]

out = tools\image_tu.bin, the patched executable's memory image at the module base (0x82000000);
the patched XEX header goes next to it (.hdr). With a fourth argument the unpatched image is
written too (what tools\xeximage.py makes, without its dependencies).
Needs tools\lzxdelta\lzxdelta.exe (build line in tools\lzxdelta\lzxdelta.c).
The steps are the kernel's (the SDK's XexModule::ApplyPatch): patch the header, take the new
image key from it, decrypt the patch body with the key under it, apply the delta blocks.
"""
import hashlib
import os
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
RETAIL_KEY = bytes.fromhex('20B185A59D28FDC340583FBB0896BF91')


# --- AES-128 decryption (no crypto module needed) ---------------------------------------------
def _tables():
    sbox = [0] * 256
    p = q = 1
    while True:
        p = p ^ ((p << 1) & 0xFF) ^ (0x1B if p & 0x80 else 0)
        q ^= q << 1
        q ^= q << 2
        q ^= q << 4
        q &= 0xFF
        if q & 0x80:
            q ^= 0x09
        x = q ^ (q << 1 | q >> 7) ^ (q << 2 | q >> 6) ^ (q << 3 | q >> 5) ^ (q << 4 | q >> 4)
        sbox[p] = (x ^ 0x63) & 0xFF
        if p == 1:
            break
    sbox[0] = 0x63
    inv = [0] * 256
    for i, v in enumerate(sbox):
        inv[v] = i

    def mul(a, b):
        r = 0
        while b:
            if b & 1:
                r ^= a
            a = ((a << 1) & 0xFF) ^ (0x1B if a & 0x80 else 0)
            b >>= 1
        return r

    td0 = [mul(s, 14) << 24 | mul(s, 9) << 16 | mul(s, 13) << 8 | mul(s, 11) for s in inv]
    td1 = [(v >> 8) | (v & 0xFF) << 24 for v in td0]
    td2 = [(v >> 8) | (v & 0xFF) << 24 for v in td1]
    td3 = [(v >> 8) | (v & 0xFF) << 24 for v in td2]
    return sbox, inv, td0, td1, td2, td3


SBOX, INV, TD0, TD1, TD2, TD3 = _tables()


def _decrypt_keys(key):
    w = list(struct.unpack('>4I', key))
    rcon = 1
    for i in range(4, 44):
        t = w[i - 1]
        if i % 4 == 0:
            t = ((t << 8) | (t >> 24)) & 0xFFFFFFFF
            t = SBOX[t >> 24] << 24 | SBOX[(t >> 16) & 255] << 16 | SBOX[(t >> 8) & 255] << 8 | SBOX[t & 255]
            t ^= rcon << 24
            rcon = ((rcon << 1) ^ (0x11B if rcon & 0x80 else 0)) & 0xFF
        w.append(w[i - 4] ^ t)
    dk = []
    for r in range(10, -1, -1):
        words = w[r * 4:r * 4 + 4]
        if 0 < r < 10:
            words = [TD0[SBOX[v >> 24]] ^ TD1[SBOX[(v >> 16) & 255]] ^ TD2[SBOX[(v >> 8) & 255]] ^ TD3[SBOX[v & 255]]
                     for v in words]
        dk.append(words)
    return dk


def aes_cbc_decrypt(key, data, iv=b'\0' * 16):
    dk = _decrypt_keys(key)
    out = bytearray(len(data))
    p0, p1, p2, p3 = struct.unpack('>4I', iv)
    k0 = dk[0]
    mid = dk[1:10]
    kl = dk[10]
    td0, td1, td2, td3, inv = TD0, TD1, TD2, TD3, INV
    for at in range(0, len(data) & ~15, 16):
        c0, c1, c2, c3 = struct.unpack_from('>4I', data, at)
        s0, s1, s2, s3 = c0 ^ k0[0], c1 ^ k0[1], c2 ^ k0[2], c3 ^ k0[3]
        for k in mid:
            t0 = td0[s0 >> 24] ^ td1[(s3 >> 16) & 255] ^ td2[(s2 >> 8) & 255] ^ td3[s1 & 255] ^ k[0]
            t1 = td0[s1 >> 24] ^ td1[(s0 >> 16) & 255] ^ td2[(s3 >> 8) & 255] ^ td3[s2 & 255] ^ k[1]
            t2 = td0[s2 >> 24] ^ td1[(s1 >> 16) & 255] ^ td2[(s0 >> 8) & 255] ^ td3[s3 & 255] ^ k[2]
            t3 = td0[s3 >> 24] ^ td1[(s2 >> 16) & 255] ^ td2[(s1 >> 8) & 255] ^ td3[s0 & 255] ^ k[3]
            s0, s1, s2, s3 = t0, t1, t2, t3
        t0 = (inv[s0 >> 24] << 24 | inv[(s3 >> 16) & 255] << 16 | inv[(s2 >> 8) & 255] << 8 | inv[s1 & 255]) ^ kl[0]
        t1 = (inv[s1 >> 24] << 24 | inv[(s0 >> 16) & 255] << 16 | inv[(s3 >> 8) & 255] << 8 | inv[s2 & 255]) ^ kl[1]
        t2 = (inv[s2 >> 24] << 24 | inv[(s1 >> 16) & 255] << 16 | inv[(s0 >> 8) & 255] << 8 | inv[s3 & 255]) ^ kl[2]
        t3 = (inv[s3 >> 24] << 24 | inv[(s2 >> 16) & 255] << 16 | inv[(s1 >> 8) & 255] << 8 | inv[s0 & 255]) ^ kl[3]
        struct.pack_into('>4I', out, at, t0 ^ p0, t1 ^ p1, t2 ^ p2, t3 ^ p3)
        p0, p1, p2, p3 = c0, c1, c2, c3
    return bytes(out)


assert aes_cbc_decrypt(bytes(range(16)), bytes.fromhex('69c4e0d86a7b0430d8cdb78070b4c55a')) == \
    bytes.fromhex('00112233445566778899aabbccddeeff')


# --- XEX ------------------------------------------------------------------------------------
def u32(d, o):
    return struct.unpack_from('>I', d, o)[0]


def opt_header(d, key):
    for i in range(u32(d, 0x14)):
        k, v = struct.unpack_from('>II', d, 0x18 + i * 8)
        if k == key:
            return v
    return None


def lzxdelta(buffer, runs, window, capacity):
    """buffer patched by the record runs, as bytes of the capacity."""
    exe = os.path.join(HERE, 'lzxdelta', 'lzxdelta.exe')
    with tempfile.TemporaryDirectory() as tmp:
        buf, rec = os.path.join(tmp, 'buffer.bin'), os.path.join(tmp, 'records.bin')
        open(buf, 'wb').write(buffer)
        with open(rec, 'wb') as f:
            for run in runs:
                f.write(struct.pack('<I', len(run)))
                f.write(run)
        subprocess.run([exe, buf, rec, str(window), str(capacity)], check=True)
        return open(buf, 'rb').read()


def unpack_image(xex):
    """The memory image of a retail XEX (AES + LZX)."""
    sec, ffi = u32(xex, 0x10), opt_header(xex, 0x3FF)
    image_size = u32(xex, sec + 4)
    info_size, enc, comp = struct.unpack_from('>IHH', xex, ffi)
    assert enc == 1 and comp == 2, (enc, comp)
    window = u32(xex, ffi + 8)
    session = aes_cbc_decrypt(RETAIL_KEY, xex[sec + 0x150:sec + 0x160])
    body = aes_cbc_decrypt(session, xex[u32(xex, 8):])
    # Each block starts with the next block's (size, sha1), then 16-bit-sized LZX chunks.
    size, digest = struct.unpack_from('>I20s', xex, ffi + 12)
    p, stream = 0, bytearray()
    while size:
        block = body[p:p + size]
        assert hashlib.sha1(block).digest() == digest, 'block hash mismatch at %x' % p
        nsize, ndigest = struct.unpack_from('>I20s', block, 0)
        q = 24
        while True:
            n = struct.unpack_from('>H', block, q)[0]
            q += 2
            if not n:
                break
            stream += block[q:q + n]
            q += n
        p += size
        size, digest = nsize, ndigest
    exe = os.path.join(HERE, 'lzxdelta', 'lzxdelta.exe')
    with tempfile.TemporaryDirectory() as tmp:
        src, out = os.path.join(tmp, 'lzx.bin'), os.path.join(tmp, 'image.bin')
        open(src, 'wb').write(stream)
        subprocess.run([exe, '-d', src, out, str(window), str(image_size)], check=True)
        return open(out, 'rb').read()


def version(v):
    return '%d.%d.%d.%d' % (v >> 28, (v >> 24) & 15, (v >> 8) & 0xFFFF, v & 255)


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    xex = open(sys.argv[1], 'rb').read()
    xexp = open(sys.argv[2], 'rb').read()
    out_path = sys.argv[3] if len(sys.argv) > 3 else os.path.join(HERE, 'image_tu.bin')
    assert xex[:4] == b'XEX2' and xexp[:4] == b'XEX2'

    desc = opt_header(xexp, 0x5FF)
    assert desc is not None, 'not a patch: no delta patch descriptor'
    (size, target_ver, source_ver) = struct.unpack_from('>III', xexp, desc)
    digest_source = xexp[desc + 0xC:desc + 0x20]
    image_key_source = xexp[desc + 0x20:desc + 0x30]
    (target_headers, hdr_src_off, hdr_src_size, hdr_dst_off,
     img_src_off, img_src_size, img_dst_off) = struct.unpack_from('>7I', xexp, desc + 0x30)
    ffi = opt_header(xexp, 0x3FF)
    info_size, enc, comp = struct.unpack_from('>IHH', xexp, ffi)
    window = u32(xexp, ffi + 8)
    block_size, block_hash = struct.unpack_from('>I20s', xexp, ffi + 12)
    print('patch: %s -> %s, window %x' % (version(source_ver), version(target_ver), window))

    sec = u32(xex, 0x10)
    if hashlib.sha1(xex[sec + 8:sec + 0x108]).digest() != digest_source:
        print('warning: the patch is for another build of the executable (signature hash differs)')
    orig_session = aes_cbc_decrypt(RETAIL_KEY, xex[sec + 0x150:sec + 0x160])

    # Header.
    header = bytearray(xex[:u32(xex, 8)])
    if not target_headers:
        target_headers = hdr_dst_off + hdr_src_size
    capacity = max(len(header), target_headers)
    header += bytes(capacity - len(header))
    if hdr_src_off:
        header[hdr_dst_off:hdr_dst_off + hdr_src_size] = header[hdr_src_off:hdr_src_off + hdr_src_size]
    if target_headers < len(header):
        header[target_headers:] = bytes(len(header) - target_headers)
    info_len = struct.unpack_from('>H', xexp, desc + 0x4C + 10)[0] + 0xC
    header = lzxdelta(bytes(header), [xexp[desc + 0x4C:desc + 0x4C + info_len]], window, capacity)[:target_headers]

    sec = u32(header, 0x10)
    new_image_size = u32(header, sec + 4)
    base_session = aes_cbc_decrypt(RETAIL_KEY, header[sec + 0x150:sec + 0x160])
    psec = u32(xexp, 0x10)
    patch_session = aes_cbc_decrypt(base_session, xexp[psec + 0x150:psec + 0x160])
    assert aes_cbc_decrypt(base_session, image_key_source) == orig_session, 'the patch does not match this default.xex'

    # Image.
    body = xexp[u32(xexp, 8):]
    if enc == 1:
        body = aes_cbc_decrypt(patch_session, body)
    else:
        assert enc == 0, enc
    base = unpack_image(xex)
    if len(sys.argv) > 4:
        open(sys.argv[4], 'wb').write(base)
    image = bytearray(base)
    old_image_size = len(image)
    capacity = max(old_image_size, new_image_size, img_dst_off + img_src_size)
    image += bytes(capacity - len(image))
    if img_src_off:
        image[img_dst_off:img_dst_off + img_src_size] = image[img_src_off:img_src_off + img_src_size]
    target_size = img_dst_off + img_src_size
    if target_size < old_image_size:
        image[target_size:old_image_size] = bytes(old_image_size - target_size)
    runs, p = [], 0
    while block_size:
        block = body[p:p + block_size]
        assert hashlib.sha1(block).digest() == block_hash, 'patch block hash mismatch at %x (wrong key?)' % p
        next_size, next_hash = struct.unpack_from('>I20s', block, 0)
        runs.append(block[24:])
        p += block_size
        block_size, block_hash = next_size, next_hash
    image = lzxdelta(bytes(image), runs, window, capacity)[:new_image_size]

    open(out_path, 'wb').write(image)
    open(os.path.splitext(out_path)[0] + '.hdr', 'wb').write(header)
    entry = opt_header(header, 0x10100)
    print('%s: %d bytes (was %d), %d patch blocks, entry point %08X' % (
        out_path, len(image), old_image_size, len(runs), entry or 0))


main()
