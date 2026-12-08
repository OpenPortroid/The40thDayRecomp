// cyrillic_fonts.cpp - The game's Scaleform fonts with the Cyrillic letters.
//
// Every menu, the HUD and the loading screens draw their text with the two
// fonts of the font library fonts_EFIGS_SF.xxx (GFxUI.int [FontLib]; the
// movies ask for "$Submit" and "$UnitedSans"). The package holds two
// GFxMovieInfo objects, each a Scaleform movie with the font, and their
// atlases (Texture2D, DXT5):
//  - Shared_Font_Submit: Submit, an all-capitals stencil face; 243 glyphs
//    (Latin-1 and the Windows-1252 punctuation) on a 1024x512 page, nominal
//    size 88;
//  - Shared_Font_UnitedSans: United Sans Cd Bd twice (font 1 for
//    "$UnitedSans", font 2 the same face by its own name with the button
//    pictures and more punctuation), 728 glyphs on a 1024x256 page, nominal
//    size 48.
// Neither has Cyrillic. The package is rebuilt with the letters added to
// each font (DefineFont3: the codes, the advances, empty bounds;
// FontTextureInfo: a rectangle of the atlas and the pen's origin in it), so
// the Russian text (game_language.cpp) is real Unicode:
//  - letters that look like Latin ones (А В Е К М Н О Р С Т Х, а е о р с у
//    х, Ё ё) are the font's own Latin glyphs;
//  - И and Я are the font's N and R mirrored, Й is that И with a breve;
//  - the others are drawn with the Windows face closest to the font
//    (Bahnschrift's widths and weights, Impact, Arial...), picked by how
//    well its Latin matches the atlas's (same cap height, width fitted),
//    at the atlas's scale; the advance comes from the face's in the same
//    proportion as its Latin to the font's;
//  - Submit has no lower case (its Latin lower case are capitals): а-я are
//    А-Я again.
// The new glyphs go where the page is empty, on whole 4x4 blocks: every
// other block stays the disc's, bit for bit. The UnitedSans page is full: it
// becomes 1024x512 with the new glyphs below. The Xbox 360's tiling does not
// depend on the height, so its first 256 rows are the disc's bytes as they
// were and keyboard_prompts.cpp (which draws keys over the button glyphs of
// that page) still knows it by them.
//
// The package is LZX-compressed (XMemCompress: 32 KB frames, each after its
// size) in 128 KB blocks; the rebuilt one is stored uncompressed, the
// changed objects appended at its end (the export table points there).
#include "cyrillic_fonts.h"
#include "ue3_fonts.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <rex/logging.h>
#include <rex/system/lzx.h>

namespace ao2::cyrillic
{
  namespace
  {
    namespace fs = std::filesystem;

    // ---------------------------------------------------------------------
    // Bytes
    // ---------------------------------------------------------------------

    uint32_t Be32(const uint8_t *p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
    uint16_t Be16(const uint8_t *p) { return uint16_t(p[0] << 8 | p[1]); }
    void PutBe32(uint8_t *p, uint32_t v)
    {
      p[0] = uint8_t(v >> 24);
      p[1] = uint8_t(v >> 16);
      p[2] = uint8_t(v >> 8);
      p[3] = uint8_t(v);
    }
    uint16_t Le16(const uint8_t *p) { return uint16_t(p[0] | p[1] << 8); }
    uint32_t Le32(const uint8_t *p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }
    float LeF32(const uint8_t *p)
    {
      uint32_t v = Le32(p);
      float f;
      std::memcpy(&f, &v, 4);
      return f;
    }

    struct Out
    {
      std::vector<uint8_t> d;
      void U8(uint32_t v) { d.push_back(uint8_t(v)); }
      void U16(uint32_t v)
      {
        d.push_back(uint8_t(v));
        d.push_back(uint8_t(v >> 8));
      }
      void U32(uint32_t v)
      {
        U16(v & 0xFFFF);
        U16(v >> 16);
      }
      void F32(float f)
      {
        uint32_t v;
        std::memcpy(&v, &f, 4);
        U32(v);
      }
      void Bytes(const uint8_t *p, size_t n) { d.insert(d.end(), p, p + n); }
    };

    // ---------------------------------------------------------------------
    // The package
    // ---------------------------------------------------------------------

    struct Export
    {
      std::string name, cls;
      uint32_t size = 0, offset = 0;
      size_t entry = 0; // where its SerialSize is in the export table (SerialOffset follows)
    };

    struct Package
    {
      std::vector<uint8_t> d; // decompressed
      std::vector<std::string> names;
      std::vector<Export> exports;
      size_t flags_at = 0, compression_at = 0;

      const uint8_t *Data(const Export &e) const { return d.data() + e.offset; }
      const Export *Find(std::string_view name) const
      {
        for (const Export &e : exports)
          if (e.name == name)
            return &e;
        return nullptr;
      }
    };

    // One XMemCompress block: the LZX frames without their size headers.
    std::vector<uint8_t> StripFrames(const uint8_t *p, size_t n)
    {
      std::vector<uint8_t> out;
      size_t i = 0;
      while (i + 2 <= n)
      {
        uint32_t size;
        if (p[i] == 0xFF)
        {
          if (i + 5 > n)
            break;
          size = Be16(p + i + 3);
          i += 5;
        }
        else
        {
          size = Be16(p + i);
          i += 2;
        }
        if (!size || i + size > n)
          break;
        out.insert(out.end(), p + i, p + i + size);
        i += size;
      }
      return out;
    }

    bool ReadPackage(const std::string &file, Package &pkg)
    {
      const uint8_t *f = reinterpret_cast<const uint8_t *>(file.data());
      size_t n = file.size();
      if (n < 64 || Be32(f) != 0x9E2A83C1)
        return false;
      size_t o = 8;
      auto u32 = [&]() -> uint32_t {
        uint32_t v = o + 4 <= n ? Be32(f + o) : 0;
        o += 4;
        return v;
      };
      u32(); // total header size
      int32_t folder = int32_t(u32());
      o += folder >= 0 ? size_t(folder) : size_t(-int64_t(folder)) * 2;
      pkg.flags_at = o;
      u32();
      uint32_t name_count = u32(), name_offset = u32();
      uint32_t export_count = u32(), export_offset = u32();
      u32(); // imports
      u32();
      u32(); // depends
      o += 16;
      uint32_t generations = u32();
      o += size_t(generations) * 12;
      u32(); // engine
      u32(); // cooker
      pkg.compression_at = o;
      uint32_t compression = u32();
      uint32_t chunks = u32();
      if (o + size_t(chunks) * 16 > n || (chunks && compression != 4))
        return false;
      struct Chunk
      {
        uint32_t uoff, usize, coff, csize;
      };
      std::vector<Chunk> list(chunks);
      size_t total = n;
      for (Chunk &c : list)
      {
        c = {u32(), u32(), u32(), u32()};
        total = std::max<size_t>(c.uoff + size_t(c.usize), chunks ? 0 : n);
      }
      if (chunks)
      {
        total = 0;
        for (const Chunk &c : list)
          total = std::max<size_t>(total, size_t(c.uoff) + c.usize);
        pkg.d.assign(total, 0);
        std::memcpy(pkg.d.data(), f, std::min<size_t>(list[0].uoff, n));
        for (const Chunk &c : list)
        {
          if (size_t(c.coff) + 16 > n || Be32(f + c.coff) != 0x9E2A83C1)
            return false;
          uint32_t block = Be32(f + c.coff + 4), usum = Be32(f + c.coff + 12);
          if (!block)
            return false;
          size_t blocks = (usum + block - 1) / block;
          size_t table = c.coff + 16, data = table + blocks * 8, u = c.uoff;
          for (size_t b = 0; b < blocks; ++b)
          {
            uint32_t cs = Be32(f + table + b * 8), us = Be32(f + table + b * 8 + 4);
            if (data + cs > n || u + us > pkg.d.size())
              return false;
            std::vector<uint8_t> raw = StripFrames(f + data, cs);
            if (lzx_decompress(raw.data(), raw.size(), pkg.d.data() + u, us, 0x20000, nullptr, 0) != 0)
              return false;
            data += cs;
            u += us;
          }
        }
      }
      else
      {
        pkg.d.assign(f, f + n);
      }

      const uint8_t *d = pkg.d.data();
      n = pkg.d.size();
      o = name_offset;
      for (uint32_t i = 0; i < name_count; ++i)
      {
        if (o + 4 > n)
          return false;
        int32_t len = int32_t(Be32(d + o));
        o += 4;
        if (len < 0 || o + size_t(len) + 8 > n)
          return false;
        pkg.names.emplace_back(reinterpret_cast<const char *>(d + o), len ? size_t(len - 1) : 0);
        o += size_t(len) + 8; // the name and its flags
      }
      auto name = [&](uint32_t index, uint32_t number) {
        std::string s = index < pkg.names.size() ? pkg.names[index] : "?";
        return number ? s + "_" + std::to_string(number - 1) : s;
      };
      struct Raw
      {
        int32_t cls;
        std::string name;
      };
      std::vector<Raw> raws;
      o = export_offset;
      for (uint32_t i = 0; i < export_count; ++i)
      {
        if (o + 68 > n)
          return false;
        Export e;
        int32_t cls = int32_t(Be32(d + o));
        e.name = name(Be32(d + o + 12), Be32(d + o + 16));
        e.entry = o + 32;
        e.size = Be32(d + o + 32);
        e.offset = Be32(d + o + 36);
        o += 40;
        uint32_t components = Be32(d + o);
        o += 4 + size_t(components) * 12 + 4; // the component map, the export flags
        uint32_t net = Be32(d + o);
        o += 4 + size_t(net) * 4 + 16; // the net objects, the package's GUID
        if (size_t(e.offset) + e.size > n)
          return false;
        raws.push_back({cls, e.name});
        pkg.exports.push_back(std::move(e));
      }
      // The class names (the classes are imports: ClassPackage, ClassName,
      // Outer, ObjectName - the last is the class's name).
      uint32_t import_count = Be32(f + 36), import_offset = Be32(f + 40);
      size_t at = 8 + 4 + 4 + (folder >= 0 ? size_t(folder) : size_t(-int64_t(folder)) * 2) + 4 + 16;
      (void)at;
      for (size_t i = 0; i < raws.size(); ++i)
      {
        int32_t cls = raws[i].cls;
        if (cls < 0 && size_t(-cls) <= import_count)
        {
          size_t io = import_offset + size_t(-cls - 1) * 28;
          if (io + 28 <= n)
            pkg.exports[i].cls = name(Be32(d + io + 20), Be32(d + io + 24));
        }
      }
      return true;
    }

    // ---------------------------------------------------------------------
    // The atlases: Xbox 360 tiled DXT5
    // ---------------------------------------------------------------------

    // XGAddress2DTiledOffset: the element index of (x, y) on a tiled surface
    // `w` elements wide, `bpp` bytes each.
    uint32_t TiledIndex(uint32_t x, uint32_t y, uint32_t w, uint32_t bpp)
    {
      uint32_t aw = (w + 31) & ~31u;
      uint32_t lb = (bpp >> 2) + ((bpp >> 1) >> (bpp >> 2));
      uint32_t macro = ((x >> 5) + (y >> 5) * (aw >> 5)) << (lb + 7);
      uint32_t micro = ((x & 7) + ((y & 6) << 2)) << lb;
      uint32_t off = macro + ((micro & ~15u) << 1) + (micro & 15) + ((y & 8) << (3 + lb)) + ((y & 1) << 4);
      return (((off & ~511u) << 3) + ((off & 448) << 2) + (off & 63) + ((y & 16) << 7) +
              (((((y & 8) >> 2) + (x >> 3)) & 3) << 6)) >>
             lb;
    }

    struct Atlas
    {
      int w = 0, h = 0;
      std::vector<std::array<uint8_t, 16>> blocks; // little-endian DXT5, rows of w / 4
      std::vector<uint8_t> alpha;                  // decoded
      std::vector<uint8_t> dirty;                  // per block: to encode from `alpha`

      int Bw() const { return w / 4; }
      uint8_t A(int x, int y) const { return x < 0 || y < 0 || x >= w || y >= h ? 0 : alpha[size_t(y) * w + x]; }
    };

    void DecodeAlpha(const std::array<uint8_t, 16> &b, uint8_t out[16])
    {
      int a0 = b[0], a1 = b[1];
      int lut[8] = {a0, a1};
      if (a0 > a1)
        for (int i = 1; i < 7; ++i)
          lut[i + 1] = ((7 - i) * a0 + i * a1) / 7;
      else
      {
        for (int i = 1; i < 5; ++i)
          lut[i + 1] = ((5 - i) * a0 + i * a1) / 5;
        lut[6] = 0;
        lut[7] = 255;
      }
      uint64_t bits = 0;
      for (int i = 0; i < 6; ++i)
        bits |= uint64_t(b[2 + i]) << (8 * i);
      for (int k = 0; k < 16; ++k)
        out[k] = uint8_t(lut[(bits >> (3 * k)) & 7]);
    }

    // The guest's base level (tiled, 16-bit big-endian words) -> atlas.
    Atlas LoadAtlas(const uint8_t *data, int w, int h)
    {
      Atlas a;
      a.w = w;
      a.h = h;
      int bw = w / 4, bh = h / 4;
      a.blocks.resize(size_t(bw) * bh);
      a.dirty.assign(a.blocks.size(), 0);
      a.alpha.assign(size_t(w) * h, 0);
      for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x)
        {
          const uint8_t *src = data + size_t(TiledIndex(x, y, bw, 16)) * 16;
          std::array<uint8_t, 16> &b = a.blocks[size_t(y) * bw + x];
          for (int i = 0; i < 16; i += 2)
          {
            b[i] = src[i + 1];
            b[i + 1] = src[i];
          }
          uint8_t px[16];
          DecodeAlpha(b, px);
          for (int k = 0; k < 16; ++k)
            a.alpha[size_t(y * 4 + k / 4) * w + x * 4 + k % 4] = px[k];
        }
      return a;
    }

    // A block of white with this alpha: the 8-level ramp between its least
    // and greatest alpha, the nearest level for each texel.
    std::array<uint8_t, 16> EncodeBlock(const uint8_t px[16])
    {
      int hi = 0, lo = 255;
      for (int k = 0; k < 16; ++k)
      {
        hi = std::max<int>(hi, px[k]);
        lo = std::min<int>(lo, px[k]);
      }
      std::array<uint8_t, 16> b{};
      int levels[8] = {hi, lo};
      for (int i = 1; i < 7; ++i)
        levels[i + 1] = ((7 - i) * hi + i * lo) / 7;
      uint64_t bits = 0;
      for (int k = 0; k < 16; ++k)
      {
        int best = 0;
        if (hi != lo)
          for (int i = 1; i < 8; ++i)
            if (std::abs(levels[i] - px[k]) < std::abs(levels[best] - px[k]))
              best = i;
        bits |= uint64_t(best) << (3 * k);
      }
      // hi == lo: index 0 everywhere, whichever mode a0 <= a1 picks.
      b[0] = uint8_t(hi);
      b[1] = uint8_t(lo);
      for (int i = 0; i < 6; ++i)
        b[2 + i] = uint8_t(bits >> (8 * i));
      b[8] = b[10] = 0xFF; // white (565)
      b[9] = b[11] = 0xFF;
      return b;
    }

    // The atlas as the guest's base level.
    std::vector<uint8_t> StoreAtlas(Atlas &a)
    {
      int bw = a.Bw(), bh = a.h / 4;
      std::vector<uint8_t> out(size_t(bw) * bh * 16);
      for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x)
        {
          size_t i = size_t(y) * bw + x;
          if (a.dirty[i])
          {
            uint8_t px[16];
            for (int k = 0; k < 16; ++k)
              px[k] = a.alpha[size_t(y * 4 + k / 4) * a.w + x * 4 + k % 4];
            a.blocks[i] = EncodeBlock(px);
          }
          uint8_t *dst = out.data() + size_t(TiledIndex(x, y, bw, 16)) * 16;
          for (int k = 0; k < 16; k += 2)
          {
            dst[k] = a.blocks[i][k + 1];
            dst[k + 1] = a.blocks[i][k];
          }
        }
      return out;
    }

    // ---------------------------------------------------------------------
    // The fonts (Scaleform tags, little-endian)
    // ---------------------------------------------------------------------

    struct Font3
    {
      size_t tag = 0; // index in the movie's tags
      uint16_t id = 0;
      uint8_t flags = 0;
      std::string name;
      std::vector<uint8_t> head;   // id .. name
      std::vector<uint8_t> offsets; // the (stripped) offset table and the code table's offset
      std::vector<uint16_t> codes;
      int16_t ascent = 0, descent = 0, leading = 0;
      std::vector<int16_t> advances;
      std::vector<uint8_t> bounds; // as stored
      std::vector<uint8_t> kerning; // count and pairs, as stored
      size_t added_bounds = 0;

      int Index(uint16_t code) const
      {
        for (size_t i = 0; i < codes.size(); ++i)
          if (codes[i] == code)
            return int(i);
        return -1;
      }
    };

    struct TexGlyph
    {
      float u0, v0, u1, v1, ou, ov;
    };

    struct TexInfo
    {
      size_t tag = 0;
      std::vector<uint8_t> head; // texture id, format, file name
      uint16_t w = 0, h = 0;
      uint8_t pad = 0;
      uint16_t nominal = 0;
      std::vector<TexGlyph> glyphs;
      std::vector<std::pair<uint16_t, std::vector<std::pair<uint16_t, uint16_t>>>> fonts;

      // The texture glyph of a font's glyph, -1 if none.
      int Of(uint16_t font, int glyph) const
      {
        for (const auto &[id, pairs] : fonts)
          if (id == font)
            for (const auto &[g, t] : pairs)
              if (g == glyph)
                return t;
        return -1;
      }
      std::vector<std::pair<uint16_t, uint16_t>> *Pairs(uint16_t font)
      {
        for (auto &[id, pairs] : fonts)
          if (id == font)
            return &pairs;
        return nullptr;
      }
    };

    struct Tag
    {
      uint16_t code;
      std::vector<uint8_t> body;
    };

    struct Movie
    {
      std::vector<uint8_t> header; // "GFX" .. the frame count
      std::vector<Tag> tags;
    };

    size_t RectBytes(const uint8_t *p) { return (5 + 4 * (p[0] >> 3) + 7) / 8; }

    bool ParseMovie(const uint8_t *m, size_t n, Movie &movie)
    {
      if (n < 16 || std::memcmp(m, "GFX", 3) != 0)
        return false;
      size_t o = 8 + RectBytes(m + 8) + 4;
      movie.header.assign(m, m + o);
      while (o + 2 <= n)
      {
        uint16_t h = Le16(m + o);
        o += 2;
        uint32_t len = h & 0x3F;
        if (len == 0x3F)
        {
          if (o + 4 > n)
            return false;
          len = Le32(m + o);
          o += 4;
        }
        if (o + len > n)
          return false;
        movie.tags.push_back({uint16_t(h >> 6), std::vector<uint8_t>(m + o, m + o + len)});
        o += len;
        if ((h >> 6) == 0)
          break;
      }
      return true;
    }

    std::vector<uint8_t> WriteMovie(const Movie &movie)
    {
      Out out;
      out.Bytes(movie.header.data(), movie.header.size());
      for (const Tag &t : movie.tags)
      {
        if (t.body.size() < 0x3F && t.code != 75 && t.code != 1002)
          out.U16(uint32_t(t.code) << 6 | uint32_t(t.body.size()));
        else
        {
          out.U16(uint32_t(t.code) << 6 | 0x3F);
          out.U32(uint32_t(t.body.size()));
        }
        out.Bytes(t.body.data(), t.body.size());
      }
      uint32_t len = uint32_t(out.d.size());
      std::memcpy(out.d.data() + 4, &len, 4);
      return out.d;
    }

    // DefineFont3 of a texture font: no shapes (one zero offset, then the
    // code table's offset), wide codes, a layout.
    bool ParseFont3(const Tag &t, Font3 &f)
    {
      const uint8_t *p = t.body.data();
      size_t n = t.body.size(), o = 0;
      if (n < 7)
        return false;
      f.id = Le16(p);
      f.flags = p[2];
      uint8_t name_len = p[4];
      o = 5 + name_len;
      if (o + 2 > n)
        return false;
      f.head.assign(p, p + o);
      f.name.assign(reinterpret_cast<const char *>(p + 5), name_len ? name_len - 1 : 0);
      uint16_t count = Le16(p + o);
      o += 2;
      bool wide_offsets = f.flags & 0x08;
      size_t osz = wide_offsets ? 4 : 2;
      if (!(f.flags & 0x04) || !(f.flags & 0x80) || o + 2 * osz > n)
        return false;
      uint32_t first = wide_offsets ? Le32(p + o) : Le16(p + o);
      uint32_t table = wide_offsets ? Le32(p + o + osz) : Le16(p + o + osz);
      if (first != 0 || table != 2 * osz)
        return false;
      f.offsets.assign(p + o, p + o + 2 * osz);
      o += 2 * osz;
      if (o + size_t(count) * 4 + 6 > n)
        return false;
      for (uint16_t i = 0; i < count; ++i)
        f.codes.push_back(Le16(p + o + i * 2));
      o += size_t(count) * 2;
      f.ascent = int16_t(Le16(p + o));
      f.descent = int16_t(Le16(p + o + 2));
      f.leading = int16_t(Le16(p + o + 4));
      o += 6;
      for (uint16_t i = 0; i < count; ++i)
        f.advances.push_back(int16_t(Le16(p + o + i * 2)));
      o += size_t(count) * 2;
      // The bounds: a RECT each, byte-aligned.
      size_t start = o;
      for (uint16_t i = 0; i < count; ++i)
      {
        if (o >= n)
          return false;
        o += RectBytes(p + o);
      }
      f.bounds.assign(p + start, p + o);
      f.kerning.assign(p + o, p + n);
      return true;
    }

    std::vector<uint8_t> WriteFont3(const Font3 &f)
    {
      Out out;
      out.Bytes(f.head.data(), f.head.size());
      out.U16(uint32_t(f.codes.size()));
      out.Bytes(f.offsets.data(), f.offsets.size());
      for (uint16_t c : f.codes)
        out.U16(c);
      out.U16(uint16_t(f.ascent));
      out.U16(uint16_t(f.descent));
      out.U16(uint16_t(f.leading));
      for (int16_t a : f.advances)
        out.U16(uint16_t(a));
      out.Bytes(f.bounds.data(), f.bounds.size());
      for (size_t i = 0; i < f.added_bounds; ++i)
        out.U8(0); // an empty RECT (0 bits a field)
      out.Bytes(f.kerning.data(), f.kerning.size());
      return out.d;
    }

    bool ParseTexInfo(const Tag &t, TexInfo &ti)
    {
      const uint8_t *p = t.body.data();
      size_t n = t.body.size();
      if (n < 7)
        return false;
      size_t o = 7 + p[6];
      if (o + 9 > n)
        return false;
      ti.head.assign(p, p + o);
      ti.w = Le16(p + o);
      ti.h = Le16(p + o + 2);
      ti.pad = p[o + 4];
      ti.nominal = Le16(p + o + 5);
      uint16_t count = Le16(p + o + 7);
      o += 9;
      if (o + size_t(count) * 24 + 2 > n)
        return false;
      for (uint16_t i = 0; i < count; ++i, o += 24)
        ti.glyphs.push_back({LeF32(p + o), LeF32(p + o + 4), LeF32(p + o + 8), LeF32(p + o + 12), LeF32(p + o + 16),
                             LeF32(p + o + 20)});
      uint16_t fonts = Le16(p + o);
      o += 2;
      for (uint16_t i = 0; i < fonts; ++i)
      {
        if (o + 4 > n)
          return false;
        uint16_t id = Le16(p + o), k = Le16(p + o + 2);
        o += 4;
        if (o + size_t(k) * 4 > n)
          return false;
        std::vector<std::pair<uint16_t, uint16_t>> pairs;
        for (uint16_t j = 0; j < k; ++j, o += 4)
          pairs.push_back({Le16(p + o), Le16(p + o + 2)});
        ti.fonts.push_back({id, std::move(pairs)});
      }
      return o == n;
    }

    std::vector<uint8_t> WriteTexInfo(const TexInfo &ti)
    {
      Out out;
      out.Bytes(ti.head.data(), ti.head.size());
      out.U16(ti.w);
      out.U16(ti.h);
      out.U8(ti.pad);
      out.U16(ti.nominal);
      out.U16(uint32_t(ti.glyphs.size()));
      for (const TexGlyph &g : ti.glyphs)
      {
        out.F32(g.u0);
        out.F32(g.v0);
        out.F32(g.u1);
        out.F32(g.v1);
        out.F32(g.ou);
        out.F32(g.ov);
      }
      out.U16(uint32_t(ti.fonts.size()));
      for (const auto &[id, pairs] : ti.fonts)
      {
        out.U16(id);
        out.U16(uint32_t(pairs.size()));
        for (const auto &[g, t] : pairs)
        {
          out.U16(g);
          out.U16(t);
        }
      }
      return out.d;
    }

    // ---------------------------------------------------------------------
    // Glyph images
    // ---------------------------------------------------------------------

    // Coverage (0..255) with the pen's origin: the pen is at column `ox`,
    // the baseline at row `oy` (both may lie outside the image).
    struct Raster
    {
      int w = 0, h = 0;
      std::vector<uint8_t> a;
      int ox = 0, oy = 0;
      float advance = 0; // pixels

      uint8_t At(int x, int y) const { return x < 0 || y < 0 || x >= w || y >= h ? 0 : a[size_t(y) * w + x]; }
      // The ink's box (coverage >= half), relative to the pen.
      bool Ink(int &x0, int &y0, int &x1, int &y1) const
      {
        x0 = y0 = INT32_MAX;
        x1 = y1 = INT32_MIN;
        for (int y = 0; y < h; ++y)
          for (int x = 0; x < w; ++x)
            if (a[size_t(y) * w + x] >= 128)
            {
              x0 = std::min(x0, x - ox);
              x1 = std::max(x1, x - ox + 1);
              y0 = std::min(y0, y - oy);
              y1 = std::max(y1, y - oy + 1);
            }
        return x0 != INT32_MAX;
      }
    };

    Raster Mirror(const Raster &r)
    {
      Raster m = r;
      for (int y = 0; y < r.h; ++y)
        for (int x = 0; x < r.w; ++x)
          m.a[size_t(y) * r.w + x] = r.a[size_t(y) * r.w + (r.w - 1 - x)];
      // About the middle of the advance: the texel at x - ox from the pen
      // goes to advance - (x - ox) - 1, so w - 1 - x - ox' is that.
      m.ox = r.w - int(std::lround(r.advance)) - r.ox;
      return m;
    }

    // A face of Windows'.
    struct Face
    {
      const wchar_t *name;
      int weight;
    };

    class Gdi
    {
    public:
      Gdi() : dc_(CreateCompatibleDC(nullptr)) {}
      ~Gdi()
      {
        Select(nullptr);
        DeleteDC(dc_);
      }
      Gdi(const Gdi &) = delete;
      Gdi &operator=(const Gdi &) = delete;

      // The face at `height` pixels (character height), `width` the average
      // character width (0: the face's own), drawn 4x larger and averaged.
      bool Use(const Face &face, int height, int width)
      {
        Select(CreateFontW(-height * kSs, width * kSs, 0, 0, face.weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face.name));
        if (!font_)
          return false;
        wchar_t actual[LF_FACESIZE] = {};
        GetTextFaceW(dc_, LF_FACESIZE, actual);
        return _wcsicmp(actual, face.name) == 0;
      }
      int AverageWidth()
      {
        TEXTMETRICW tm{};
        GetTextMetricsW(dc_, &tm);
        return (tm.tmAveCharWidth + kSs / 2) / kSs;
      }
      bool Has(wchar_t ch)
      {
        WORD index = 0xFFFF;
        return GetGlyphIndicesW(dc_, &ch, 1, &index, GGI_MARK_NONEXISTING_GLYPHS) != GDI_ERROR && index != 0xFFFF;
      }
      bool Draw(wchar_t ch, Raster &r)
      {
        if (!Has(ch))
          return false;
        GLYPHMETRICS gm{};
        MAT2 identity{{0, 1}, {0, 0}, {0, 0}, {0, 1}};
        DWORD size = GetGlyphOutlineW(dc_, ch, GGO_GRAY8_BITMAP, &gm, 0, nullptr, &identity);
        if (size == GDI_ERROR)
          return false;
        std::vector<uint8_t> bits(size ? size : 1);
        if (size && GetGlyphOutlineW(dc_, ch, GGO_GRAY8_BITMAP, &gm, size, bits.data(), &identity) == GDI_ERROR)
          return false;
        int bw = size ? int(gm.gmBlackBoxX) : 0, bh = size ? int(gm.gmBlackBoxY) : 0;
        int pitch = (bw + 3) & ~3;
        // The image's corner relative to the pen (4x pixels, y down).
        int left = gm.gmptGlyphOrigin.x, top = -gm.gmptGlyphOrigin.y;
        auto floor_div = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
        int x0 = floor_div(left, kSs), y0 = floor_div(top, kSs);
        int x1 = floor_div(left + bw + kSs - 1, kSs), y1 = floor_div(top + bh + kSs - 1, kSs);
        r.w = std::max(0, x1 - x0);
        r.h = std::max(0, y1 - y0);
        r.ox = -x0;
        r.oy = -y0;
        r.advance = float(gm.gmCellIncX) / kSs;
        std::vector<uint32_t> sum(size_t(r.w) * r.h, 0);
        for (int y = 0; y < bh; ++y)
          for (int x = 0; x < bw; ++x)
          {
            int v = bits[size_t(y) * pitch + x]; // 0..64
            int px = floor_div(left + x, kSs) - x0, py = floor_div(top + y, kSs) - y0;
            sum[size_t(py) * r.w + px] += uint32_t(v);
          }
        r.a.resize(sum.size());
        for (size_t i = 0; i < sum.size(); ++i)
          r.a[i] = uint8_t(std::min<uint32_t>(255, (sum[i] * 255 + 32 * kSs * kSs) / (64u * kSs * kSs)));
        return true;
      }

    private:
      static constexpr int kSs = 4;
      void Select(HFONT font)
      {
        if (old_)
          SelectObject(dc_, old_);
        old_ = nullptr;
        if (font_)
          DeleteObject(font_);
        font_ = font;
        if (font_)
          old_ = static_cast<HFONT>(SelectObject(dc_, font_));
      }
      HDC dc_;
      HFONT font_ = nullptr;
      HGDIOBJ old_ = nullptr;
    };

    // A glyph of the atlas as a raster (alpha), with its pen's origin.
    Raster FromAtlas(const Atlas &a, const TexGlyph &g, float advance_px)
    {
      int x0 = int(std::floor(g.u0 * a.w + 0.001f)), y0 = int(std::floor(g.v0 * a.h + 0.001f));
      int x1 = int(std::ceil(g.u1 * a.w - 0.001f)), y1 = int(std::ceil(g.v1 * a.h - 0.001f));
      Raster r;
      r.w = std::max(0, x1 - x0);
      r.h = std::max(0, y1 - y0);
      r.a.resize(size_t(r.w) * r.h);
      for (int y = 0; y < r.h; ++y)
        for (int x = 0; x < r.w; ++x)
          r.a[size_t(y) * r.w + x] = a.A(x0 + x, y0 + y);
      r.ox = int(std::lround(g.ou * a.w)) - x0;
      r.oy = int(std::lround(g.ov * a.h)) - y0;
      r.advance = advance_px;
      return r;
    }

    // How unlike two glyphs are (0 same .. 1), their ink boxes' left sides
    // and baselines on each other.
    double Unlike(const Raster &a, const Raster &b)
    {
      int ax0, ay0, ax1, ay1, bx0, by0, bx1, by1;
      if (!a.Ink(ax0, ay0, ax1, ay1) || !b.Ink(bx0, by0, bx1, by1))
        return 1.0;
      int w = std::max(ax1 - ax0, bx1 - bx0) + 2, top = std::min(ay0, by0) - 1, bottom = std::max(ay1, by1) + 1;
      double diff = 0, total = 0;
      for (int y = top; y < bottom; ++y)
        for (int x = -1; x < w; ++x)
        {
          int va = a.At(ax0 + x + a.ox, y + a.oy), vb = b.At(bx0 + x + b.ox, y + b.oy);
          diff += std::abs(va - vb);
          total += std::max(va, vb);
        }
      return total > 0 ? diff / total : 1.0;
    }

    // A Windows face fitted to a font of the atlas.
    struct Fit
    {
      Face face{};
      int height = 0, width = 0;
      double unlike = 2.0;
      double units = 0; // the font's advance units per pixel of the atlas
    };

    struct Reference
    {
      wchar_t ch;
      Raster atlas;
      int advance; // the font's units
    };

    Fit FitFace(Gdi &gdi, const Face &face, const std::vector<Reference> &refs, int cap_height)
    {
      Fit fit;
      fit.face = face;
      // The height for the atlas's cap height (H's ink).
      Raster h;
      if (!gdi.Use(face, 200, 0) || !gdi.Draw(L'H', h))
        return fit;
      int x0, y0, x1, y1;
      if (!h.Ink(x0, y0, x1, y1) || y1 - y0 <= 0)
        return fit;
      fit.height = std::max(4, int(std::lround(200.0 * cap_height / (y1 - y0))));
      // The width: the capitals' ink as wide as the atlas's.
      auto ink_width = [&](const Raster &r) {
        int a, b, c, d;
        return r.Ink(a, b, c, d) ? c - a : 0;
      };
      if (!gdi.Use(face, fit.height, 0))
        return fit;
      double ours = 0, theirs = 0;
      for (const Reference &ref : refs)
      {
        Raster r;
        if (ref.ch >= L'a' || !gdi.Draw(ref.ch, r))
          continue;
        ours += ink_width(r);
        theirs += ink_width(ref.atlas);
      }
      if (ours <= 0)
        return fit;
      int natural = gdi.AverageWidth();
      fit.width = std::max(1, int(std::lround(natural * theirs / ours)));
      if (!gdi.Use(face, fit.height, fit.width))
        return fit;
      double unlike = 0;
      std::vector<double> units;
      for (const Reference &ref : refs)
      {
        Raster r;
        if (!gdi.Draw(ref.ch, r))
          return fit;
        unlike += Unlike(r, ref.atlas);
        if (r.advance > 0)
          units.push_back(ref.advance / r.advance);
      }
      std::sort(units.begin(), units.end());
      fit.unlike = unlike / double(refs.size());
      fit.units = units.empty() ? 0 : units[units.size() / 2];
      return fit;
    }

    // ---------------------------------------------------------------------
    // The letters
    // ---------------------------------------------------------------------

    // Each Cyrillic letter: the Latin glyph it is, or how it is made.
    enum class Make
    {
      kLatin,  // the font's glyph of `latin`
      kMirror, // `latin` mirrored
      kBreve,  // `latin` mirrored, with the face's breve over it (Й)
      kDraw,   // drawn with the face
    };
    struct Letter
    {
      wchar_t ch;
      Make make;
      wchar_t latin;
    };

    std::vector<Letter> Letters(bool lower_case)
    {
      std::vector<Letter> out;
      const wchar_t *upper = L"АБВГДЕЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ";
      static const std::map<wchar_t, wchar_t> kSame = {
          {L'А', L'A'}, {L'В', L'B'}, {L'Е', L'E'}, {L'К', L'K'}, {L'М', L'M'}, {L'Н', L'H'}, {L'О', L'O'},
          {L'Р', L'P'}, {L'С', L'C'}, {L'Т', L'T'}, {L'Х', L'X'}, {L'а', L'a'}, {L'е', L'e'}, {L'о', L'o'},
          {L'р', L'p'}, {L'с', L'c'}, {L'у', L'y'}, {L'х', L'x'}, {L'Ё', 0xCB}, {L'ё', 0xEB}};
      auto add = [&](wchar_t ch) {
        if (auto it = kSame.find(ch); it != kSame.end())
          out.push_back({ch, Make::kLatin, it->second});
        else if (ch == L'И')
          out.push_back({ch, Make::kMirror, L'N'});
        else if (ch == L'Я')
          out.push_back({ch, Make::kMirror, L'R'});
        else if (ch == L'Й')
          out.push_back({ch, Make::kBreve, L'N'});
        else
          out.push_back({ch, Make::kDraw, 0});
      };
      for (const wchar_t *p = upper; *p; ++p)
        add(*p);
      add(L'Ё');
      if (lower_case)
      {
        for (const wchar_t *p = upper; *p; ++p)
          add(wchar_t(*p + 0x20));
        add(L'ё');
      }
      return out;
    }

    // Faces to try for a font, the likeliest first.
    const std::vector<Face> &Candidates()
    {
      static const std::vector<Face> kFaces = {
          {L"Bahnschrift SemiBold Condensed", 600},
          {L"Bahnschrift Condensed", 700},
          {L"Bahnschrift Condensed", 400},
          {L"Bahnschrift SemiBold SemiConden", 600},
          {L"Bahnschrift SemiCondensed", 700},
          {L"Bahnschrift SemiBold", 600},
          {L"Bahnschrift", 700},
          {L"Impact", 400},
          {L"Arial Narrow", 700},
          {L"Arial", 700},
          {L"Arial", 900},
          {L"Tahoma", 700},
          {L"Segoe UI", 700},
          {L"Segoe UI", 900},
          {L"Franklin Gothic Medium Cond", 400},
          {L"Agency FB", 700},
      };
      return kFaces;
    }

    // ---------------------------------------------------------------------
    // Placing glyphs on the atlas
    // ---------------------------------------------------------------------

    class Packer
    {
    public:
      Packer(int w, int h, int min_y) : bw_(w / 4), bh_(h / 4), used_(size_t(bw_) * bh_, 0), min_by_(min_y / 4) {}
      // A rectangle (texels) already taken.
      void Take(float x0, float y0, float x1, float y1)
      {
        int bx0 = std::max(0, int(std::floor(x0 - 1)) / 4), by0 = std::max(0, int(std::floor(y0 - 1)) / 4);
        int bx1 = std::min(bw_ - 1, int(std::ceil(x1 + 1)) / 4), by1 = std::min(bh_ - 1, int(std::ceil(y1 + 1)) / 4);
        for (int y = by0; y <= by1; ++y)
          for (int x = bx0; x <= bx1; ++x)
            used_[size_t(y) * bw_ + x] = 1;
      }
      // Room for w x h texels (whole blocks), left to right, top to bottom.
      bool Place(int w, int h, int &x, int &y)
      {
        int nw = (w + 3) / 4, nh = (h + 3) / 4;
        for (int by = min_by_; by + nh <= bh_; ++by)
          for (int bx = 0; bx + nw <= bw_; ++bx)
          {
            bool free = true;
            for (int j = 0; j < nh && free; ++j)
              for (int i = 0; i < nw && free; ++i)
                free = !used_[size_t(by + j) * bw_ + bx + i];
            if (!free)
              continue;
            for (int j = 0; j < nh; ++j)
              for (int i = 0; i < nw; ++i)
                used_[size_t(by + j) * bw_ + bx + i] = 1;
            x = bx * 4;
            y = by * 4;
            return true;
          }
        return false;
      }

    private:
      int bw_, bh_;
      std::vector<uint8_t> used_;
      int min_by_;
    };

    // ---------------------------------------------------------------------
    // One font movie
    // ---------------------------------------------------------------------

    struct FontMovie
    {
      const Export *movie_export = nullptr, *texture_export = nullptr;
      std::vector<uint8_t> movie_data;   // the export's data, rebuilt
      std::vector<uint8_t> texture_data; // the export's data, rebuilt
      uint32_t texture_mip_at = 0;       // where the mip's data begins in texture_data
    };

    // The texture export's layout: SizeY's value, the mip's bulk data header
    // (flags, count, size, offset) and the trailing SizeX, SizeY.
    struct TextureLayout
    {
      size_t size_y_at = 0, mip_at = 0; // mip_at: the bulk header
      uint32_t w = 0, h = 0;
    };

    bool ReadTextureLayout(const Package &pkg, const Export &e, TextureLayout &t)
    {
      const uint8_t *d = pkg.Data(e);
      size_t n = e.size;
      if (n < 24)
        return false;
      t.w = Be32(d + n - 8);
      t.h = Be32(d + n - 4);
      uint32_t size = (t.w / 4) * (t.h / 4) * 16;
      // Tagged properties: name, type, size, array index, value.
      size_t o = 4;
      auto name = [&](size_t at) {
        uint32_t i = Be32(d + at);
        return i < pkg.names.size() ? pkg.names[i] : std::string();
      };
      while (o + 24 <= n)
      {
        std::string prop = name(o);
        if (prop == "None")
        {
          o += 8;
          break;
        }
        std::string type = name(o + 8);
        uint32_t len = Be32(d + o + 16);
        size_t value = o + 24;
        if (prop == "SizeY" && type == "IntProperty")
          t.size_y_at = value;
        o = value + (type == "BoolProperty" ? 4 : len);
      }
      // The source art (bulk data, empty), the mip count, the first mip.
      for (size_t at = o; at + 20 <= n; ++at)
        if (Be32(d + at + 4) == size && Be32(d + at + 8) == size && Be32(d + at + 12) == e.offset + at + 16)
        {
          t.mip_at = at;
          break;
        }
      return t.size_y_at && t.mip_at && t.mip_at + 16 + size + 8 <= n;
    }

    // The GFX movie inside a GFxMovieInfo: the array property's tag
    // (name, type, size, index) and count before it.
    struct MovieLayout
    {
      size_t gfx_at = 0, length = 0;
    };

    bool ReadMovieLayout(const Package &pkg, const Export &e, MovieLayout &m)
    {
      const uint8_t *d = pkg.Data(e);
      for (size_t at = 16; at + 8 < e.size; ++at)
        if (std::memcmp(d + at, "GFX", 3) == 0)
        {
          uint32_t count = Be32(d + at - 4), size = Be32(d + at - 12);
          if (size != count + 4 || at + count > e.size || Le32(d + at + 4) != count)
            return false;
          m.gfx_at = at;
          m.length = count;
          return true;
        }
      return false;
    }

    struct Built
    {
      std::vector<uint8_t> movie, texture;
    };

    // The font movie `movie_name` (and its atlas `texture_name`) with the
    // Cyrillic letters; `grow`: the atlas doubles its height, the new glyphs
    // below the old ones.
    bool BuildFontMovie(const Package &pkg, const char *movie_name, const char *texture_name, bool lower_case,
                        bool grow, const fs::path &dump_dir, Built &built, std::vector<std::string> &report)
    {
      const Export *me = pkg.Find(movie_name), *te = pkg.Find(texture_name);
      MovieLayout ml;
      TextureLayout tl;
      if (!me || !te || !ReadMovieLayout(pkg, *me, ml) || !ReadTextureLayout(pkg, *te, tl))
      {
        REXLOG_WARN("cyrillic_fonts: {} is not as expected", movie_name);
        return false;
      }
      Movie movie;
      const uint8_t *md = pkg.Data(*me);
      if (!ParseMovie(md + ml.gfx_at, ml.length, movie))
        return false;
      std::vector<Font3> fonts;
      TexInfo tex;
      bool have_tex = false;
      for (size_t i = 0; i < movie.tags.size(); ++i)
      {
        if (movie.tags[i].code == 75)
        {
          Font3 f;
          if (!ParseFont3(movie.tags[i], f))
          {
            REXLOG_WARN("cyrillic_fonts: {}: a font not as expected", movie_name);
            return false;
          }
          f.tag = i;
          fonts.push_back(std::move(f));
        }
        else if (movie.tags[i].code == 1002)
        {
          if (have_tex || !ParseTexInfo(movie.tags[i], tex))
            return false;
          tex.tag = i;
          have_tex = true;
        }
      }
      if (fonts.empty() || !have_tex || tex.w != tl.w || tex.h != tl.h)
        return false;

      const uint8_t *td = pkg.Data(*te);
      Atlas atlas = LoadAtlas(td + tl.mip_at + 16, int(tl.w), int(tl.h));
      int old_h = atlas.h;
      if (grow)
      {
        // Twice as high: the new rows transparent (white, alpha 0).
        int bw = atlas.Bw();
        uint8_t zero[16] = {};
        std::array<uint8_t, 16> empty = EncodeBlock(zero);
        atlas.h *= 2;
        atlas.blocks.resize(size_t(bw) * (atlas.h / 4), empty);
        atlas.dirty.resize(atlas.blocks.size(), 0);
        atlas.alpha.resize(size_t(atlas.w) * atlas.h, 0);
        for (TexGlyph &g : tex.glyphs)
        {
          g.v0 *= 0.5f;
          g.v1 *= 0.5f;
          g.ov *= 0.5f;
        }
        tex.h = uint16_t(atlas.h);
      }

      Packer packer(atlas.w, atlas.h, grow ? old_h : 0);
      for (const TexGlyph &g : tex.glyphs)
        packer.Take(g.u0 * atlas.w, g.v0 * atlas.h, g.u1 * atlas.w, g.v1 * atlas.h);

      Gdi gdi;
      // The images drawn once, shared by the fonts of the movie that draw
      // them the same: the letter with the face and size it was drawn with,
      // or (mirrored) the Latin glyph it was made from.
      std::map<std::string, int> drawn; // -> texture glyph of the first font that drew it
      // The face each font drew with: a font that is another one under a
      // longer name (United Sans Cd Bd_48pt_st) draws with that one's.
      std::vector<std::pair<std::string, Face>> faces;
      const int pad = tex.pad;

      for (Font3 &font : fonts)
      {
        auto latin = [&](wchar_t ch) -> std::optional<std::pair<int, int>> {
          int gi = font.Index(uint16_t(ch));
          int ti = gi < 0 ? -1 : tex.Of(font.id, gi);
          if (ti < 0)
            return std::nullopt;
          return std::pair{gi, ti};
        };
        // The references: Latin letters of this font.
        std::vector<Reference> refs;
        const wchar_t *sample = lower_case ? L"HOEKMPCTXABDNRaeopcx" : L"HOEKMPCTXABDNRSUL";
        double units_guess = 0;
        for (const wchar_t *p = sample; *p; ++p)
          if (auto l = latin(*p))
            refs.push_back({*p, FromAtlas(atlas, tex.glyphs[size_t(l->second)], 0), font.advances[size_t(l->first)]});
        if (refs.size() < 5)
        {
          REXLOG_WARN("cyrillic_fonts: {}: too few Latin glyphs", font.name);
          return false;
        }
        int cap = 0;
        {
          int x0, y0, x1, y1;
          if (refs[0].atlas.Ink(x0, y0, x1, y1))
            cap = y1 - y0;
        }
        Fit best;
        std::vector<Face> candidates = Candidates();
        // Picked by eye (tools/loc/fontsample.py): the closest fit drew
        // United Sans' letters a weight too heavy.
        if (std::string_view(font.name).starts_with("United Sans Cd Bd"))
          candidates = {{L"Bahnschrift Condensed", 500}};
        for (const auto &[name, face] : faces)
          if (std::string_view(font.name).starts_with(name))
            candidates = {face};
        for (const Face &face : candidates)
        {
          Fit fit = FitFace(gdi, face, refs, cap);
          if (fit.units > 0 && fit.unlike < best.unlike)
            best = fit;
        }
        if (best.units <= 0 || !gdi.Use(best.face, best.height, best.width))
        {
          REXLOG_WARN("cyrillic_fonts: {}: no Windows face to draw with", font.name);
          return false;
        }
        units_guess = best.units;
        faces.push_back({font.name, best.face});
        char face_name[64] = {};
        WideCharToMultiByte(CP_UTF8, 0, best.face.name, -1, face_name, sizeof(face_name) - 1, nullptr, nullptr);
        report.push_back(std::string(font.name) + ": " + face_name + " " + std::to_string(best.face.weight) + ", " +
                         std::to_string(best.height) + " px, width " + std::to_string(best.width) +
                         ", unlike " + std::to_string(best.unlike));
        for (Reference &ref : refs)
          ref.atlas.advance = float(ref.advance / units_guess);

        // The atlas raster of a Latin glyph with its advance in pixels.
        auto latin_raster = [&](wchar_t ch, Raster &r, int &advance) {
          auto l = latin(ch);
          if (!l)
            return false;
          advance = font.advances[size_t(l->first)];
          r = FromAtlas(atlas, tex.glyphs[size_t(l->second)], float(advance / units_guess));
          return true;
        };

        auto pairs = tex.Pairs(font.id);
        if (!pairs)
          return false;
        std::vector<Letter> letters = Letters(true);
        for (const Letter &letter : letters)
        {
          if (font.Index(uint16_t(letter.ch)) >= 0)
            continue;
          int advance = 0;
          int texture = -1;
          wchar_t source = letter.ch;
          if (!lower_case && letter.ch >= L'а' && letter.ch <= L'я')
            source = wchar_t(letter.ch - 0x20);
          else if (!lower_case && letter.ch == L'ё')
            source = L'Ё';
          if (source != letter.ch)
          {
            // Submit: the capital's glyph again.
            int gi = font.Index(uint16_t(source));
            if (gi < 0)
              continue;
            advance = font.advances[size_t(gi)];
            texture = tex.Of(font.id, gi);
            if (texture < 0)
              continue;
            tex.glyphs.push_back(tex.glyphs[size_t(texture)]);
            texture = int(tex.glyphs.size()) - 1;
          }
          else if (letter.make == Make::kLatin)
          {
            auto l = latin(letter.latin);
            if (!l)
              continue;
            advance = font.advances[size_t(l->first)];
            tex.glyphs.push_back(tex.glyphs[size_t(l->second)]);
            texture = int(tex.glyphs.size()) - 1;
          }
          else
          {
            // Drawn: by the face and size; mirrored: by the Latin glyph.
            std::string key = std::to_string(int(letter.ch)) + ":";
            if (letter.make == Make::kDraw)
            {
              char face_name[64] = {};
              WideCharToMultiByte(CP_UTF8, 0, best.face.name, -1, face_name, sizeof(face_name) - 1, nullptr, nullptr);
              key += std::string(face_name) + ":" + std::to_string(best.face.weight) + ":" +
                     std::to_string(best.height) + ":" + std::to_string(best.width);
            }
            else if (auto l = latin(letter.latin))
              key += "latin:" + std::to_string(l->second);
            auto it = drawn.find(key);
            Raster r;
            if (it != drawn.end())
            {
              // Drawn for the movie's other font (the same face and size).
              tex.glyphs.push_back(tex.glyphs[size_t(it->second)]);
              texture = int(tex.glyphs.size()) - 1;
              Raster again;
              if (gdi.Draw(letter.ch, again))
                advance = int(std::lround(again.advance * units_guess));
              if (letter.make != Make::kDraw)
              {
                int a = 0;
                Raster unused;
                if (latin_raster(letter.latin, unused, a))
                  advance = a;
              }
            }
            else
            {
              bool ok = false;
              if (letter.make == Make::kDraw)
              {
                ok = gdi.Draw(letter.ch, r);
                advance = int(std::lround(r.advance * units_guess));
              }
              else
              {
                Raster base;
                ok = latin_raster(letter.latin, base, advance);
                if (ok)
                  r = Mirror(base);
                if (ok && letter.make == Make::kBreve)
                {
                  // The face's Й above its И's top is the breve; it goes as
                  // high over our И.
                  Raster i, short_i;
                  int ix0, iy0, ix1, iy1, sx0, sy0, sx1, sy1, rx0, ry0, rx1, ry1;
                  if (gdi.Draw(L'И', i) && gdi.Draw(L'Й', short_i) && i.Ink(ix0, iy0, ix1, iy1) &&
                      short_i.Ink(sx0, sy0, sx1, sy1) && r.Ink(rx0, ry0, rx1, ry1))
                  {
                    int lift = ry0 - iy0; // our top relative to the face's
                    int top = std::min(sy0 + lift, ry0) - 1;
                    // A larger raster for the breve above.
                    Raster g;
                    int extra = std::max(0, -(top + r.oy));
                    g.w = r.w;
                    g.h = r.h + extra;
                    g.ox = r.ox;
                    g.oy = r.oy + extra;
                    g.advance = r.advance;
                    g.a.assign(size_t(g.w) * g.h, 0);
                    for (int y = 0; y < r.h; ++y)
                      for (int x = 0; x < r.w; ++x)
                        g.a[size_t(y + extra) * g.w + x] = r.a[size_t(y) * r.w + x];
                    int shift = ((rx0 + rx1) - (sx0 + sx1)) / 2; // centered over our ink
                    for (int y = 0; y < short_i.h; ++y)
                    {
                      int fy = y - short_i.oy; // relative to the baseline
                      if (fy >= iy0 - 1)
                        continue; // not the breve
                      int ty = fy + lift + g.oy;
                      for (int x = 0; x < short_i.w; ++x)
                      {
                        int tx = x - short_i.ox + shift + g.ox;
                        if (ty >= 0 && ty < g.h && tx >= 0 && tx < g.w)
                          g.a[size_t(ty) * g.w + tx] = std::max(g.a[size_t(ty) * g.w + tx], short_i.a[size_t(y) * short_i.w + x]);
                      }
                    }
                    r = std::move(g);
                  }
                }
              }
              if (!ok || r.w <= 0 || r.h <= 0)
              {
                REXLOG_WARN("cyrillic_fonts: {}: cannot make U+{:04X}", font.name, unsigned(letter.ch));
                continue;
              }
              // On the atlas with the font's padding around it.
              int x, y;
              if (!packer.Place(r.w + 2 * pad, r.h + 2 * pad, x, y))
              {
                REXLOG_WARN("cyrillic_fonts: {}: the atlas is full", font.name);
                return false;
              }
              for (int j = 0; j < r.h; ++j)
                for (int i = 0; i < r.w; ++i)
                  atlas.alpha[size_t(y + pad + j) * atlas.w + x + pad + i] = r.a[size_t(j) * r.w + i];
              for (int by = y / 4; by <= (y + r.h + 2 * pad - 1) / 4; ++by)
                for (int bx = x / 4; bx <= (x + r.w + 2 * pad - 1) / 4; ++bx)
                  atlas.dirty[size_t(by) * atlas.Bw() + bx] = 1;
              float W = float(atlas.w), H = float(atlas.h);
              tex.glyphs.push_back({float(x) / W, float(y) / H, float(x + r.w + 2 * pad) / W,
                                    float(y + r.h + 2 * pad) / H, float(x + pad + r.ox) / W,
                                    float(y + pad + r.oy) / H});
              texture = int(tex.glyphs.size()) - 1;
              drawn[key] = texture;
            }
          }
          if (texture < 0)
            continue;
          font.codes.push_back(uint16_t(letter.ch));
          font.advances.push_back(int16_t(std::clamp(advance, 0, 32767)));
          ++font.added_bounds;
          pairs->push_back({uint16_t(font.codes.size() - 1), uint16_t(texture)});
        }
        // The game's UE3 fonts have 256 characters (ue3_fonts.cpp), so the
        // Russian text gives the letters Latin-1 codes (GameSlot): those
        // slots get the letters too.
        for (const Letter &letter : letters)
        {
          int code = GameSlot(letter.ch);
          if (code < 0x80 || letter.ch == L'Ё' || letter.ch == L'ё')
            continue;
          int from = font.Index(uint16_t(letter.ch));
          int texture = from < 0 ? -1 : tex.Of(font.id, from);
          if (texture < 0)
            continue;
          uint16_t slot = uint16_t(code);
          int to = font.Index(slot);
          if (to < 0)
          {
            font.codes.push_back(slot);
            font.advances.push_back(font.advances[size_t(from)]);
            ++font.added_bounds;
            pairs->push_back({uint16_t(font.codes.size() - 1), uint16_t(texture)});
            continue;
          }
          font.advances[size_t(to)] = font.advances[size_t(from)];
          bool set = false;
          for (auto &[g, t] : *pairs)
            if (g == to)
            {
              t = uint16_t(texture);
              set = true;
            }
          if (!set)
            pairs->push_back({uint16_t(to), uint16_t(texture)});
        }
        movie.tags[font.tag].body = WriteFont3(font);
      }
      movie.tags[tex.tag].body = WriteTexInfo(tex);

      // The movie back into its export: the array's tag size and count.
      std::vector<uint8_t> gfx = WriteMovie(movie);
      built.movie.assign(md, md + ml.gfx_at);
      built.movie.insert(built.movie.end(), gfx.begin(), gfx.end());
      built.movie.insert(built.movie.end(), md + ml.gfx_at + ml.length, md + me->size);
      PutBe32(built.movie.data() + ml.gfx_at - 4, uint32_t(gfx.size()));
      PutBe32(built.movie.data() + ml.gfx_at - 12, uint32_t(gfx.size() + 4));

      // The texture: its size, the mip's data. Its offset in the package is
      // set when the package is written.
      std::vector<uint8_t> mip = StoreAtlas(atlas);
      if (grow && std::memcmp(mip.data(), td + tl.mip_at + 16, (tl.w / 4) * (tl.h / 4) * 16) != 0)
        REXLOG_WARN("cyrillic_fonts: {}: the old rows changed", texture_name);
      uint32_t old_size = (tl.w / 4) * (tl.h / 4) * 16;
      built.texture.assign(td, td + tl.mip_at + 16);
      PutBe32(built.texture.data() + tl.size_y_at, uint32_t(atlas.h));
      PutBe32(built.texture.data() + tl.mip_at + 4, uint32_t(mip.size()));
      PutBe32(built.texture.data() + tl.mip_at + 8, uint32_t(mip.size()));
      built.texture.insert(built.texture.end(), mip.begin(), mip.end());
      built.texture.insert(built.texture.end(), td + tl.mip_at + 16 + old_size, td + te->size);
      PutBe32(built.texture.data() + built.texture.size() - 4, uint32_t(atlas.h));

      if (!dump_dir.empty())
      {
        std::error_code ec;
        fs::create_directories(dump_dir, ec);
        // 8-bit gray BMP of the alpha, top row first.
        std::vector<uint8_t> file;
        uint32_t w = uint32_t(atlas.w), h = uint32_t(atlas.h), row = (w + 3) & ~3u;
        uint32_t offset = 14 + 40 + 1024, size = offset + row * h;
        file.resize(size, 0);
        auto put32 = [&](size_t at, uint32_t v) { std::memcpy(file.data() + at, &v, 4); };
        file[0] = 'B';
        file[1] = 'M';
        put32(2, size);
        put32(10, offset);
        put32(14, 40);
        put32(18, w);
        put32(22, uint32_t(-int32_t(h)));
        file[26] = 1;
        file[28] = 8;
        put32(46, 256);
        for (uint32_t i = 0; i < 256; ++i)
          put32(54 + i * 4, i * 0x010101u);
        // The decoded result, so what is shown is what the game gets.
        Atlas check = LoadAtlas(mip.data(), atlas.w, atlas.h);
        for (uint32_t y = 0; y < h; ++y)
          std::memcpy(file.data() + offset + y * row, check.alpha.data() + size_t(y) * w, w);
        std::ofstream(dump_dir / (std::string(texture_name) + ".bmp"), std::ios::binary)
            .write(reinterpret_cast<const char *>(file.data()), std::streamsize(file.size()));
      }
      return true;
    }
  } // namespace

  std::vector<uint8_t> ReadTextureMip(const fs::path &path, std::string_view name, uint32_t size)
  {
    std::ifstream in(path, std::ios::binary);
    if (!in)
      return {};
    const std::string file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Package pkg;
    if (!ReadPackage(file, pkg))
      return {};
    const Export *e = pkg.Find(name);
    if (!e || size > e->size)
      return {};
    const uint8_t *d = pkg.Data(*e);
    for (size_t at = 0; at + 16 + size <= e->size; at += 4)
    {
      if (Be32(d + at + 4) == size && Be32(d + at + 8) == size && Be32(d + at + 12) == e->offset + at + 16)
        return {d + at + 16, d + at + 16 + size};
    }
    return {};
  }

  std::string BuildFontPackage(const std::string &package, const fs::path &dump_dir)
  {
    Package pkg;
    if (!ReadPackage(package, pkg))
    {
      REXLOG_WARN("cyrillic_fonts: the font package cannot be read");
      return {};
    }
    struct Job
    {
      const char *movie, *texture;
      bool lower_case, grow;
    };
    static const Job kJobs[] = {
        {"Shared_Font_Submit", "Shared_Font_Submit_F0", false, false},
        {"Shared_Font_UnitedSans", "Shared_Font_UnitedSans_F0", true, true},
    };
    std::vector<uint8_t> out = pkg.d;
    // Stored uncompressed: no chunks, not "store compressed".
    uint32_t flags = Be32(out.data() + pkg.flags_at) & ~0x06000000u;
    PutBe32(out.data() + pkg.flags_at, flags);
    PutBe32(out.data() + pkg.compression_at, 0);
    PutBe32(out.data() + pkg.compression_at + 4, 0);
    std::vector<std::string> report;
    for (const Job &job : kJobs)
    {
      Built built;
      if (!BuildFontMovie(pkg, job.movie, job.texture, job.lower_case, job.grow, dump_dir, built, report))
        return {};
      const Export *me = pkg.Find(job.movie), *te = pkg.Find(job.texture);
      auto append = [&](const Export &e, const std::vector<uint8_t> &data) {
        uint32_t at = uint32_t(out.size());
        out.insert(out.end(), data.begin(), data.end());
        PutBe32(out.data() + e.entry, uint32_t(data.size()));
        PutBe32(out.data() + e.entry + 4, at);
        return at;
      };
      append(*me, built.movie);
      uint32_t at = append(*te, built.texture);
      // The mip's absolute offset (its bulk data header is the 16 bytes
      // before its data; found again in the rebuilt export).
      TextureLayout tl;
      Export moved = *te;
      moved.offset = at;
      moved.size = uint32_t(built.texture.size());
      const uint8_t *d = out.data() + at;
      size_t mip_size = Be32(d + built.texture.size() - 8) / 4 * (Be32(d + built.texture.size() - 4) / 4) * 16;
      for (size_t o = 0; o + 16 <= built.texture.size(); ++o)
        if (Be32(d + o + 4) == mip_size && Be32(d + o + 8) == mip_size && Be32(d + o + 12) == te->offset + o + 16)
        {
          PutBe32(out.data() + at + o + 12, uint32_t(at + o + 16));
          break;
        }
    }
    for (const std::string &line : report)
      REXLOG_INFO("cyrillic_fonts: {}", line);
    return std::string(out.begin(), out.end());
  }
} // namespace ao2::cyrillic
