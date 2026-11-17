/* LZX delta helper for tools/xexpatch.py: applies XEX delta patch records to a buffer.
 *
 * usage: lzxdelta <buffer file> <records file> <window size> <buffer capacity>
 *        lzxdelta -d <lzx stream file> <out file> <window size> <out size>   (plain LZX, a XEX image)
 * The records file is a sequence of [u32 little-endian length][records]; each records run is a
 * list of xex2_delta_patch (old_addr, new_addr, uncompressed_len, compressed_len, data), the same
 * the kernel takes. The buffer file is read, padded with zeros to the capacity, patched and
 * written back.
 *
 * build (libmspack's lzxd.c from the SDK):
 *   clang -O2 -w -I sdk/thirdparty/libmspack/cabextract/mspack tools/lzxdelta/lzxdelta.c \
 *     sdk/thirdparty/libmspack/cabextract/mspack/lzxd.c -o tools/lzxdelta/lzxdelta.exe
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mspack.h>
#include <system.h>
#include <lzx.h>

typedef struct {
  uint8_t *data;
  size_t size, at;
} MemFile;

static int mem_read(struct mspack_file *file, void *buffer, int bytes) {
  MemFile *m = (MemFile *)file;
  size_t n = m->size - m->at < (size_t)bytes ? m->size - m->at : (size_t)bytes;
  memcpy(buffer, m->data + m->at, n);
  m->at += n;
  return (int)n;
}

static int mem_write(struct mspack_file *file, void *buffer, int bytes) {
  MemFile *m = (MemFile *)file;
  size_t n = m->size - m->at < (size_t)bytes ? m->size - m->at : (size_t)bytes;
  memcpy(m->data + m->at, buffer, n);
  m->at += n;
  return (int)n;
}

static void *mem_alloc(struct mspack_system *sys, size_t bytes) { return calloc(bytes, 1); }
static void mem_free(void *p) { free(p); }
static void mem_copy(void *src, void *dest, size_t bytes) { memcpy(dest, src, bytes); }

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }

static int lzx_delta(uint8_t *src, size_t src_len, uint8_t *dest, size_t dest_len, uint32_t window,
                     const uint8_t *ref, size_t ref_len) {
  struct mspack_system sys;
  MemFile in = {src, src_len, 0}, out = {dest, dest_len, 0};
  struct lzxd_stream *lzx;
  int bits = 0, result;
  memset(&sys, 0, sizeof(sys));
  sys.read = mem_read;
  sys.write = mem_write;
  sys.alloc = mem_alloc;
  sys.free = mem_free;
  sys.copy = mem_copy;
  while ((1u << bits) < window) bits++;
  lzx = lzxd_init(&sys, (struct mspack_file *)&in, (struct mspack_file *)&out, bits, 0, 0x8000,
                  (off_t)dest_len, 0);
  if (!lzx) return 1;
  if (ref) {
    memset(lzx->window, 0, window - ref_len);
    memcpy(lzx->window + (window - ref_len), ref, ref_len);
    lzx->ref_data_size = window;
  }
  result = lzxd_decompress(lzx, (off_t)dest_len);
  lzxd_free(lzx);
  return result;
}

static uint8_t *read_file(const char *path, size_t *size) {
  FILE *f = fopen(path, "rb");
  uint8_t *data;
  if (!f) return NULL;
  fseek(f, 0, SEEK_END);
  *size = (size_t)ftell(f);
  fseek(f, 0, SEEK_SET);
  data = (uint8_t *)malloc(*size ? *size : 1);
  if (fread(data, 1, *size, f) != *size) return NULL;
  fclose(f);
  return data;
}

int main(int argc, char **argv) {
  size_t file_size, rec_size, capacity, at = 0;
  uint8_t *file, *rec, *buffer, *ref;
  uint32_t window;
  FILE *out;
  if (argc == 6 && !strcmp(argv[1], "-d")) {
    size_t in_size, out_size = (size_t)strtoull(argv[5], NULL, 0);
    uint8_t *in = read_file(argv[2], &in_size), *image = (uint8_t *)calloc(out_size, 1);
    if (!in) return 2;
    if (lzx_delta(in, in_size, image, out_size, (uint32_t)strtoul(argv[4], NULL, 0), NULL, 0)) {
      fprintf(stderr, "lzxdelta: LZX error\n");
      return 6;
    }
    out = fopen(argv[3], "wb");
    if (!out || fwrite(image, 1, out_size, out) != out_size) return 7;
    fclose(out);
    return 0;
  }
  if (argc != 5) {
    fprintf(stderr, "usage: lzxdelta <buffer file> <records file> <window size> <capacity>\n");
    return 2;
  }
  window = (uint32_t)strtoul(argv[3], NULL, 0);
  capacity = (size_t)strtoull(argv[4], NULL, 0);
  file = read_file(argv[1], &file_size);
  rec = read_file(argv[2], &rec_size);
  if (!file || !rec || file_size > capacity) {
    fprintf(stderr, "lzxdelta: cannot read the input\n");
    return 2;
  }
  buffer = (uint8_t *)calloc(capacity, 1);
  ref = (uint8_t *)malloc(0x10000);
  memcpy(buffer, file, file_size);
  while (at + 4 <= rec_size) {
    size_t len = rec[at] | rec[at + 1] << 8 | rec[at + 2] << 16 | (size_t)rec[at + 3] << 24;
    size_t p = at + 4, end = p + len;
    if (end > rec_size) return 3;
    while (p + 12 <= end) {
      uint32_t old_addr = be32(rec + p), new_addr = be32(rec + p + 4);
      uint32_t ulen = be16(rec + p + 8), clen = be16(rec + p + 10);
      if (!old_addr && !new_addr && !ulen && !clen) break;
      p += 12;
      if ((size_t)new_addr + ulen > capacity || (size_t)old_addr + ulen > capacity) return 4;
      if (clen == 0) {
        memset(buffer + new_addr, 0, ulen);
      } else if (clen == 1) {
        memmove(buffer + new_addr, buffer + old_addr, ulen);
      } else {
        if (p + clen > end) return 5;
        /* the old data can overlap the new: take a copy as the reference */
        memcpy(ref, buffer + old_addr, ulen);
        if (lzx_delta(rec + p, clen, buffer + new_addr, ulen, window, ref, ulen)) {
          fprintf(stderr, "lzxdelta: LZX error at record %zx\n", p - 12);
          return 6;
        }
        p += clen;
      }
    }
    at = end;
  }
  out = fopen(argv[1], "wb");
  if (!out || fwrite(buffer, 1, capacity, out) != capacity) return 7;
  fclose(out);
  return 0;
}
