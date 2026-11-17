// game_language.cpp - The game's text in Russian.
//
// The disc has no Russian (English, German, French, Spanish, Italian and
// Japanese). The game (UE3) reads its text from
// AO3Game\Localization\Coalesced.<lang>: a big-endian count of strings, then
// (file name, file text) pairs, each an int32 length (with the terminating
// zero; negative = UTF-16LE characters) and the characters. In Russian the English
// Coalesced.int gets the text of localization\rus\*.int (UTF-8, the English
// files' lines with the values translated): every Key=Value of an English
// .int whose section and key (and how many times the key came before in the
// section) the Russian file has takes the Russian value.
//
// The text stays 8-bit, which the engine reads as UTF-8 (Coalesced.deu has
// its umlauts so). Coalesced.jpn has UTF-16 entries, but only for the
// engine's files: with the game's own files (AO3FrontEnd.int...) in UTF-16
// this build found none of its text at all (<?int?AO3FrontEnd...?>). The UE3
// fonts (HUD, loading screens) have 256 characters, so a Russian letter is
// the Latin-1 character of its Windows-1251 byte (К: Ê); ue3_fonts.cpp draws
// the letters there in the fonts of Startup_int.xxx, cyrillic_fonts.cpp in
// the Scaleform fonts of fonts_EFIGS_SF.xxx (menus and screens), which keep
// them at their Unicode codes as well.
//
// The files are mounted over the game's (a device over AO3Game whose
// overlay folder has the changed files, rexruntime's SetHostPathOverlay),
// with Xbox360TOC.txt and the new sizes in it. Coalesced.int keeps the disc's
// size all the same (as AoT1's, whose engine read the TOC's size): the
// editor's text (never read by the game) makes room, empty lines fill the
// rest. The voices stay English; the language the game believes it runs in
// (int) does not change, so it keeps the English packages.
//
// The disc's own languages need nothing of that: the game runs in the
// console's language, which the SDK answers with the cvar user_language
// (XLanguage: 1 English, 3 German, 4 French, 5 Spanish, 6 Italian).
#include "game_language.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <bit>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/filesystem/devices/host_path_device.h>
#include <rex/filesystem/vfs.h>
#include <rex/logging.h>
#include <rex/runtime.h>

#include "cyrillic_fonts.h"
#include "ue3_fonts.h"
#include "utils.h"

REXCVAR_DEFINE_STRING(ao2_game_language, "auto", "General",
                      "Language of the game: auto (Windows' language when the game has it, else English), en, "
                      "ru (Russian text, English voices), fr, de, es, it (the disc's, text and voices). "
                      "Co-op partners need the same voices: en and ru go together, the others only with "
                      "themselves.");
REXCVAR_DEFINE_STRING(ao2_ue3_fonts, "on", "Debug",
                      "Startup_int.xxx in Russian: on (the UE3 fonts with Russian letters), repack (the disc's "
                      "package stored as the Russian one is, no letters), off (the disc's)");
REXCVAR_DEFINE_BOOL(ao2_cyrillic_dump, false, "Debug",
                    "Write the font atlases with the Russian letters and a sample of each font as BMP "
                    "(cache\\localization\\fonts_dump)");

namespace ao2::lang
{
  namespace
  {
    namespace fs = std::filesystem;

    // The packages with the fonts: Scaleform (menus, HUD screens) and UE3
    // (HUD, loading screens, prompts).
    constexpr const char *kFontPackage = "fonts_EFIGS_SF.xxx";
    constexpr const char *kEnginePackage = "Startup_int.xxx";

    bool ReadFile(const fs::path &path, std::string &data)
    {
      std::ifstream in(path, std::ios::binary);
      if (!in)
        return false;
      data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
      return true;
    }

    // Written only when it changed (the mount reads the folder as it is).
    bool WriteFile(const fs::path &path, const std::string &data)
    {
      std::string existing;
      if (ReadFile(path, existing) && existing == data)
        return true;
      std::error_code ec;
      fs::create_directories(path.parent_path(), ec);
      std::ofstream out(path, std::ios::binary | std::ios::trunc);
      out.write(data.data(), std::streamsize(data.size()));
      return bool(out);
    }

    std::string ToLower(std::string s)
    {
      std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
      return s;
    }

    std::string Trim(std::string_view s)
    {
      while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
        s.remove_prefix(1);
      while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
        s.remove_suffix(1);
      return std::string(s);
    }

    // The Russian for the game's fonts: each letter the Latin-1 character of
    // its code (GameSlot: mostly its Windows-1251 byte, К: Ê), in UTF-8 as
    // the rest; « » as plain quotes (their codes measure as letters).
    std::string ToGameText(const std::string &utf8)
    {
      std::string out;
      out.reserve(utf8.size());
      for (size_t i = 0; i < utf8.size();)
      {
        unsigned char c = utf8[i];
        if (c >= 0xC2 && c <= 0xD1 && i + 1 < utf8.size())
        {
          unsigned code = (c & 0x1F) << 6 | (static_cast<unsigned char>(utf8[i + 1]) & 0x3F);
          int slot = ao2::cyrillic::GameSlot(wchar_t(code));
          if (code == 0xAB || code == 0xBB)
            slot = '"';
          if (slot > 0)
          {
            if (slot < 0x80)
              out += char(slot);
            else
            {
              out += char(0xC0 | slot >> 6);
              out += char(0x80 | (slot & 0x3F));
            }
            i += 2;
            continue;
          }
        }
        out += char(c);
        ++i;
      }
      return out;
    }

    // An .int's lines: (section, key, how many times the key came before in
    // the section) -> the line's value.
    using Key = std::tuple<std::string, std::string, int>;

    template <typename Fn> void ForEachLine(const std::string &text, Fn &&fn)
    {
      std::string section;
      std::map<std::pair<std::string, std::string>, int> seen;
      size_t pos = 0;
      while (pos <= text.size())
      {
        size_t nl = text.find('\n', pos);
        std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? text.size() + 1 : nl + 1;
        size_t eq = line.find('=');
        if (!line.empty() && line.front() == '[')
        {
          section = Trim(line);
          fn(line, nullptr, 0);
        }
        else if (line.empty() || line.front() == ';' || eq == std::string::npos)
        {
          fn(line, nullptr, 0);
        }
        else
        {
          std::string key = Trim(std::string_view(line).substr(0, eq));
          int n = seen[{section, key}]++;
          Key k{section, key, n};
          fn(line, &k, eq);
        }
      }
    }

    // The Russian values of an .int (UTF-8): localization\rus\<name>. Only
    // the lines that differ from the English one count.
    std::map<Key, std::string> RussianValues(const fs::path &russian_dir, const std::string &name)
    {
      std::map<Key, std::string> values;
      std::string utf8;
      if (!ReadFile(russian_dir / name, utf8))
        return values;
      if (utf8.starts_with("\xEF\xBB\xBF"))
        utf8.erase(0, 3);
      ForEachLine(utf8, [&](const std::string &line, const Key *key, size_t eq) {
        if (key)
        {
          std::string value = line.substr(eq + 1);
          if (!value.empty() && value.back() == '\r')
            value.pop_back();
          values[*key] = std::move(value);
        }
      });
      return values;
    }

    // The English .int (UTF-8) with the Russian values.
    std::string Merge(const std::string &english, const std::map<Key, std::string> &values, int &translated)
    {
      std::string out;
      out.reserve(english.size() + english.size() / 2);
      bool first = true;
      ForEachLine(english, [&](const std::string &line, const Key *key, size_t eq) {
        if (!first)
          out += '\n';
        first = false;
        auto it = key ? values.find(*key) : values.end();
        std::string value = it == values.end() ? std::string() : it->second;
        if (it == values.end() || Trim(value) == Trim(std::string_view(line).substr(eq + 1)))
        {
          out += line;
          return;
        }
        out.append(line, 0, eq + 1);
        out += value;
        if (!line.empty() && line.back() == '\r')
          out += '\r';
        ++translated;
      });
      return out;
    }

    uint32_t ReadBe32(const std::string &d, size_t at)
    {
      uint32_t v;
      std::memcpy(&v, d.data() + at, 4);
      return std::byteswap(v);
    }

    void AppendBe32(std::string &d, uint32_t v)
    {
      v = std::byteswap(v);
      d.append(reinterpret_cast<const char *>(&v), 4);
    }

    // Coalesced.int with the Russian text; empty when something is off.
    std::string RussianCoalesced(const std::string &data, const fs::path &russian_dir)
    {
      struct Entry
      {
        int32_t length; // as stored (negative: UTF-16)
        std::string bytes;
      };
      std::vector<Entry> entries;
      if (data.size() < 4)
        return {};
      uint32_t count = ReadBe32(data, 0);
      size_t at = 4;
      for (uint32_t i = 0; i < count; ++i)
      {
        if (at + 4 > data.size())
          return {};
        int32_t n = int32_t(ReadBe32(data, at));
        size_t bytes = n < 0 ? size_t(-int64_t(n)) * 2 : size_t(n);
        if (at + 4 + bytes > data.size())
          return {};
        entries.push_back({n, data.substr(at + 4, bytes)});
        at += 4 + bytes;
      }
      if (at != data.size() || count % 2)
        return {};

      int files = 0, translated = 0;
      for (size_t i = 1; i < entries.size(); i += 2)
      {
        const Entry &name = entries[i - 1];
        Entry &text = entries[i];
        // 8-bit text is UTF-8 (the German file's umlauts are).
        if (name.length <= 1 || text.length <= 1)
          continue;
        std::string path(name.bytes.data(), name.bytes.size() - 1);
        if (ToLower(path).find("\\localization\\int\\") == std::string::npos)
          continue;
        std::map<Key, std::string> values = RussianValues(russian_dir, path.substr(path.find_last_of('\\') + 1));
        if (values.empty())
          continue;
        int before = translated;
        std::string english = text.bytes.substr(0, text.bytes.size() - 1);
        std::string merged = Merge(english, values, translated);
        if (translated == before)
          continue;
        text.bytes = ToGameText(merged);
        text.bytes += '\0';
        text.length = int32_t(text.bytes.size());
        ++files;
      }
      if (!files)
      {
        REXLOG_WARN("game_language: no Russian text in {}", rex::path_to_utf8(russian_dir));
        return {};
      }
      auto serialize = [&] {
        std::string out;
        out.reserve(data.size());
        AppendBe32(out, uint32_t(entries.size()));
        for (const Entry &e : entries)
        {
          AppendBe32(out, uint32_t(e.length));
          out += e.bytes;
        }
        return out;
      };
      auto base_name = [](const Entry &name) {
        std::string path(name.bytes.data(), name.bytes.size() - 1);
        return ToLower(path.substr(path.find_last_of('\\') + 1));
      };
      // The engine reads as many bytes as Xbox360TOC.txt gives the English
      // file (the overlay's TOC is not what it goes by: a longer file was
      // cut, and every file past the English size was missing). Room for the
      // UTF-16 text: the editor's files, which the game never reads.
      std::string out = serialize();
      for (const char *editor : {"unrealed.int", "editor.int", "editortips.int"})
      {
        if (out.size() <= data.size())
          break;
        for (size_t i = 0; i < entries.size(); i += 2)
          if (entries[i].length > 1 && base_name(entries[i]) == editor)
          {
            entries.erase(entries.begin() + ptrdiff_t(i), entries.begin() + ptrdiff_t(i) + 2);
            break;
          }
        out = serialize();
      }
      if (out.size() > data.size())
      {
        REXLOG_WARN("game_language: the Russian text is {} bytes over the English", out.size() - data.size());
        return {};
      }
      // Padded to the English size with empty lines in an 8-bit file.
      Entry *pad = nullptr;
      for (size_t i = 1; i < entries.size(); i += 2)
        if (entries[i].length > 1)
          pad = &entries[i];
      if (!pad)
        return {};
      pad->bytes.insert(pad->bytes.size() - 1, data.size() - out.size(), '\n');
      pad->length = int32_t(pad->bytes.size());
      out = serialize();
      REXLOG_INFO("game_language: Russian text, {} strings in {} files", translated, files);
      return out.size() == data.size() ? out : std::string();
    }

    // The downloadable content's text. A package has whole copies of the
    // disc's files (Localization\INT\<name>.int) and files of its own
    // (INT\AO2DLC.int, Localization\DLC__<name>.int), loose and 8-bit, and the
    // game reads them over Coalesced: with a package installed the text was
    // English again. Each gets the Russian of localization\rus\<name> and of
    // localization\rus\dlc\<file name> (the strings only the package has),
    // written under overlay_root\<package folder>, which the SDK mounts in
    // place of the package's own files (content_overlay_root).
    int RussianContent(const fs::path &content_dir, const fs::path &overlay_root, const fs::path &russian_dir)
    {
      int files = 0, translated = 0;
      std::error_code ec;
      for (const auto &package : fs::directory_iterator(content_dir, ec))
      {
        fs::path localization = package.path() / "Localization";
        std::vector<fs::path> sources;
        for (const fs::path &dir : {localization, localization / "INT"})
          for (const auto &entry : fs::directory_iterator(dir, ec))
            if (entry.is_regular_file(ec) && ToLower(entry.path().extension().string()) == ".int")
              sources.push_back(entry.path());
        for (const fs::path &source : sources)
        {
          std::string name = source.filename().string();
          size_t sep = name.find("__");
          std::map<Key, std::string> values =
              RussianValues(russian_dir, sep == std::string::npos ? name : name.substr(sep + 2));
          for (auto &[key, value] : RussianValues(russian_dir / "dlc", name))
            values[key] = std::move(value);
          std::string english;
          if (values.empty() || !ReadFile(source, english))
            continue;
          // UTF-8 with its mark, as the package's German files are; a file
          // without one has Windows-1252 apostrophes.
          if (english.starts_with("\xEF\xBB\xBF"))
            english.erase(0, 3);
          else
            std::replace(english.begin(), english.end(), '\x92', '\'');
          int before = translated;
          std::string merged = Merge(english, values, translated);
          if (translated == before)
            continue;
          fs::path relative = fs::relative(source, package.path(), ec);
          if (WriteFile(overlay_root / package.path().filename() / relative, "\xEF\xBB\xBF" + ToGameText(merged)))
            ++files;
        }
      }
      if (files)
        REXLOG_INFO("game_language: Russian downloadable content text, {} strings in {} files", translated, files);
      return files;
    }

    // Xbox360TOC.txt (lines "size unpacked n ..\AO3Game\<path> sha1": the
    // second the unpacked size of a package compressed whole, else 0) with
    // the files in `sizes` (paths relative to AO3Game, lower case: the size,
    // whether stored whole).
    std::string PatchToc(const std::string &toc, const std::map<std::string, std::pair<size_t, bool>> &sizes,
                         int &patched)
    {
      std::string out;
      out.reserve(toc.size());
      size_t pos = 0;
      while (pos < toc.size())
      {
        size_t nl = toc.find('\n', pos);
        size_t end = nl == std::string::npos ? toc.size() : nl + 1;
        std::string line = toc.substr(pos, end - pos);
        pos = end;
        size_t sp = line.find(' ');
        size_t name = line.find("..\\");
        if (sp != std::string::npos && name != std::string::npos)
        {
          size_t name_end = line.find(' ', name);
          std::string path = ToLower(line.substr(name, name_end - name));
          constexpr std::string_view kPrefix = "..\\ao3game\\";
          auto it = path.starts_with(kPrefix) ? sizes.find(path.substr(kPrefix.size())) : sizes.end();
          if (it != sizes.end())
          {
            // A package stored uncompressed: no unpacked size.
            size_t sp2 = line.find(' ', sp + 1);
            std::string rest = it->second.second || sp2 == std::string::npos ? line.substr(sp) : " 0" + line.substr(sp2);
            line = std::to_string(it->second.first) + rest;
            ++patched;
          }
        }
        out += line;
      }
      return out;
    }

    // rexruntime's (the modified one) overlay of a host path device: not in
    // the released headers, so looked up by name.
    using SetOverlayFn = void (*)(const rex::filesystem::HostPathDevice *, const fs::path &);

    SetOverlayFn SetOverlay()
    {
      HMODULE runtime = GetModuleHandleW(L"rexruntime.dll");
      return runtime ? reinterpret_cast<SetOverlayFn>(GetProcAddress(
                           runtime, "?SetHostPathOverlay@filesystem@rex@@YAXPEBVHostPathDevice@12@AEBVpath@1std@@@Z"))
                     : nullptr;
    }

    // A package with Cyrillic, built again only when the disc's, the exe or
    // `kind` changed (a stamp of them next to it).
    bool BuiltPackage(const fs::path &source, const fs::path &target, const fs::path &dump_dir,
                      std::string (*build)(const std::string &, const fs::path &), const std::string &kind)
    {
      std::error_code ec;
      auto stamp_of = [&](const fs::path &p) {
        auto time = fs::last_write_time(p, ec).time_since_epoch().count();
        return std::to_string(fs::file_size(p, ec)) + ":" + std::to_string(time);
      };
      wchar_t exe[MAX_PATH] = {};
      GetModuleFileNameW(nullptr, exe, MAX_PATH);
      std::string stamp = stamp_of(source) + " " + stamp_of(exe) + " " + kind;
      fs::path stamp_path = fs::path(target).replace_extension(".stamp");
      std::string old;
      if (dump_dir.empty() && fs::exists(target, ec) && ReadFile(stamp_path, old) && old == stamp)
        return true;
      std::string package;
      if (!ReadFile(source, package))
        return false;
      std::string built = build(package, dump_dir);
      if (built.empty() || !WriteFile(target, built))
        return false;
      WriteFile(stamp_path, stamp);
      return true;
    }
  } // namespace

  std::string GameText(const std::string &utf8)
  {
    return ToGameText(utf8);
  }

  const char *Code()
  {
    // The names the cvar takes for each language.
    struct Language
    {
      std::initializer_list<const char *> names;
      const char *code;
    };
    static const Language kLanguages[] = {
        {{"en", "int", "eng", "english"}, "en"},          {{"ru", "rus", "russian"}, "ru"},
        {{"fr", "fra", "french", "francais"}, "fr"},       {{"de", "deu", "ger", "german", "deutsch"}, "de"},
        {{"es", "esn", "spa", "spanish", "espanol"}, "es"}, {{"it", "ita", "italian", "italiano"}, "it"},
    };
    std::string value = ToLower(REXCVAR_GET(ao2_game_language));
    for (const Language &language : kLanguages)
      for (const char *name : language.names)
        if (value == name)
          return language.code;
    if (value != "auto")
      REXLOG_WARN("game_language: unknown ao2_game_language '{}', auto", value);
    switch (PRIMARYLANGID(GetUserDefaultUILanguage()))
    {
    case LANG_RUSSIAN:
      return "ru";
    case LANG_FRENCH:
      return "fr";
    case LANG_GERMAN:
      return "de";
    case LANG_SPANISH:
      return "es";
    case LANG_ITALIAN:
      return "it";
    default:
      return "en";
    }
  }

  bool Russian() { return std::strcmp(Code(), "ru") == 0; }

  void Install(rex::Runtime *runtime)
  {
    static const std::pair<const char *, int> kConsole[] = {{"fr", 4}, {"de", 3}, {"es", 5}, {"it", 6}};
    int console = 1;
    for (const auto &[code, id] : kConsole)
      if (std::strcmp(Code(), code) == 0)
        console = id;
    rex::cvar::SetFlagByName("user_language", std::to_string(console));
    REXLOG_INFO("game_language: {} (console language {})", Code(), console);

    auto *vfs = runtime ? runtime->file_system() : nullptr;
    if (!Russian() || !vfs)
      return;
    SetOverlayFn set_overlay = SetOverlay();
    if (!set_overlay)
    {
      REXLOG_WARN("game_language: rexruntime.dll has no SetHostPathOverlay (the stock runtime?), English");
      return;
    }
    fs::path game = runtime->game_data_root() / "AO3Game";
    fs::path overlay = runtime->cache_root() / "localization" / "AO3Game";
    fs::path russian_dir;
    for (const fs::path &dir :
         {rex::filesystem::GetExecutableFolder() / "localization" / "rus", utils::RepoRoot() / "localization" / "rus"})
    {
      std::error_code ec;
      if (fs::is_directory(dir, ec))
      {
        russian_dir = dir;
        break;
      }
    }
    if (russian_dir.empty())
    {
      REXLOG_WARN("game_language: no localization\\rus, English");
      return;
    }

    std::map<std::string, std::pair<size_t, bool>> sizes;
    std::string english, coalesced;
    if (!ReadFile(game / "Localization" / "Coalesced.int", english) ||
        (coalesced = RussianCoalesced(english, russian_dir)).empty() ||
        !WriteFile(overlay / "Localization" / "Coalesced.int", coalesced))
    {
      REXLOG_WARN("game_language: Coalesced.int not translated, English");
      return;
    }
    sizes["localization\\coalesced.int"] = {coalesced.size(), false};

    fs::path dump = REXCVAR_GET(ao2_cyrillic_dump) ? runtime->cache_root() / "localization" / "fonts_dump" : fs::path();
    struct Fonts
    {
      const char *package;
      std::string (*build)(const std::string &, const fs::path &);
    };
    std::string ue3 = REXCVAR_GET(ao2_ue3_fonts);
    auto repack = [](const std::string &package, const fs::path &) { return ao2::cyrillic::RepackPackage(package); };
    std::vector<Fonts> packages = {Fonts{kFontPackage, ao2::cyrillic::BuildFontPackage}};
    if (ue3 != "off")
      packages.push_back(Fonts{kEnginePackage, ue3 == "repack" ? +repack : ao2::cyrillic::BuildEngineFontPackage});
    else
    {
      // The disc's: none in the overlay.
      std::error_code ec;
      fs::remove(overlay / "CookedXenon" / kEnginePackage, ec);
    }
    for (const Fonts &f : packages)
    {
      fs::path built = overlay / "CookedXenon" / f.package;
      std::error_code ec;
      std::string kind = std::string_view(f.package) == kEnginePackage
                             ? ue3 + (ao2::cyrillic::StoredWhole() ? " lzx" : " raw")
                             : "on";
      if (!BuiltPackage(game / "CookedXenon" / f.package, built, dump, f.build, kind))
      {
        // Without the letters the text would be boxes: the text stays
        // English.
        REXLOG_WARN("game_language: no Cyrillic fonts in {}, English", f.package);
        return;
      }
      bool whole = std::string_view(f.package) == kEnginePackage && ao2::cyrillic::StoredWhole();
      sizes[ToLower(std::string("cookedxenon\\") + f.package)] = {size_t(fs::file_size(built, ec)), whole};
    }

    std::string toc;
    int patched = 0;
    if (!ReadFile(game / "Xbox360TOC.txt", toc) ||
        !WriteFile(overlay / "Xbox360TOC.txt", PatchToc(toc, sizes, patched)) || patched != int(sizes.size()))
    {
      REXLOG_WARN("game_language: Xbox360TOC.txt not patched ({} of {}), English", patched, sizes.size());
      return;
    }

    // Over the game's AO3Game folder (the VFS takes the longest matching
    // mount path; action_keys' configuration folder is longer still).
    std::string root;
    if (!vfs->FindSymbolicLink("game:", root) || root.empty())
      root = "\\Device\\Harddisk0\\Partition1";
    while (!root.empty() && (root.back() == '\\' || root.back() == '/'))
      root.pop_back();
    auto device = std::make_unique<rex::filesystem::HostPathDevice>(root + "\\AO3Game", game, true);
    // Before Initialize: the device lists its folders there. Its destructor
    // takes the overlay off again.
    set_overlay(device.get(), overlay);
    if (!device->Initialize() || !vfs->RegisterDevice(std::move(device)))
    {
      REXLOG_WARN("game_language: cannot mount {}\\AO3Game", root);
      return;
    }
    REXLOG_INFO("game_language: Russian text and fonts over {}\\AO3Game ({})", root, rex::path_to_utf8(overlay));

    // The installed packages' text (rebuilt each start: a removed package
    // or translation leaves nothing behind).
    fs::path content_overlays = runtime->cache_root() / "localization" / "content";
    std::error_code ec;
    fs::remove_all(content_overlays, ec);
    for (const auto &title : fs::directory_iterator(runtime->user_data_root() / "0000000000000000", ec))
      if (RussianContent(title.path() / "00000002", content_overlays, russian_dir))
        rex::cvar::SetFlagByName("content_overlay_root", rex::path_to_utf8(content_overlays));
  }
} // namespace ao2::lang
