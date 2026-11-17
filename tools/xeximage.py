r"""Unpack default.xex (retail AES + LZX) into the memory image tools\image.bin (base 0x82000000).

usage: py -3.13 tools/xeximage.py <default.xex> <unlzx.exe> [out]
unlzx.exe = libmspack lzxd.c (from the SDK's thirdparty) + a 30-line main, built with clang.
"""
import hashlib
import os
import struct
import subprocess
import sys
import tempfile

from Crypto.Cipher import AES

RETAIL_KEY = bytes.fromhex('20B185A59D28FDC340583FBB0896BF91')

xex, unlzx = sys.argv[1:3]
out = sys.argv[3] if len(sys.argv) > 3 else os.path.join(os.path.dirname(os.path.abspath(__file__)), 'image.bin')
d = open(xex, 'rb').read()
assert d[:4] == b'XEX2'
data_off, sec_off, nhdr = struct.unpack_from('>I', d, 8)[0], struct.unpack_from('>I', d, 0x10)[0], struct.unpack_from('>I', d, 0x14)[0]
ffi = None
for i in range(nhdr):
    k, v = struct.unpack_from('>II', d, 0x18 + i * 8)
    if k == 0x000003FF:
        ffi = v
image_size = struct.unpack_from('>I', d, sec_off + 4)[0]
session = AES.new(RETAIL_KEY, AES.MODE_ECB).decrypt(d[sec_off + 0x150:sec_off + 0x160])
info_size, enc, comp = struct.unpack_from('>IHH', d, ffi)
assert enc == 1 and comp == 2, (enc, comp)
window = struct.unpack_from('>I', d, ffi + 8)[0]
body = d[data_off:]
body = AES.new(session, AES.MODE_CBC, b'\0' * 16).decrypt(body[:len(body) & ~15])

# De-block: each block starts with the next block's (size, sha1), then 16-bit-sized LZX chunks.
size, digest = struct.unpack_from('>I20s', d, ffi + 12)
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

with tempfile.TemporaryDirectory() as tmp:
    src = os.path.join(tmp, 'lzx.bin')
    open(src, 'wb').write(stream)
    subprocess.run([unlzx, src, out, str(image_size), str(window)], check=True)
print('%s: %d bytes' % (out, image_size))
