// mask_locker.cpp - Custom masks from a folder, served as EA's locker.
//
// The Masks menu has five custom slots under the presets. The masks were made
// on armyoftwo.com, stored in the player's EA "locker" and downloaded by the
// game (DirtySDK LockerApi over HTTP, ProtoHttp). EA shut it down; this is a
// locker for the masks in <game data>\CustomMasks:
//
//   custom_mask_1.png ... custom_mask_5.png    256 x 256, the texture (as the
//                                              presets in AO3Game\CustomLogos)
//   custom_mask_N_thumb.png                    64 x 64, the menu's picture
//
// maskcreator\index.html writes them. The game asks (found by tracing it):
//
//   GET <locker URL>?site=easo&cmd=dir&lkey=..&pers=<persona>&game=/eagames/AO2
//     -> <LOCKER error="0" pers=..><FILE name=.. desc=.. type=.. size=.. .../></LOCKER>
//   GET ...?cmd=get&pers=..&name=<name>&type=<type>&idnt=..&vers=..
//     -> the file's bytes, exactly `size` of them (else the game waits forever)
//
// AO3CustomLogo reads desc as "FULL|0|<slot 0-4>|1" or "THUMB|0|<slot>|1"
// (split at '|': THUMB marks the thumbnail, the third field is the slot) and
// asks for the thumbnails when the menu opens, a texture when it is chosen.
// X (Refresh custom masks) lists the folder again; at startup the masks also
// go into the game's own cache (WriteGameCache).
// The listing is a snapshot: a get answers with the bytes listed, so a file
// changed in between cannot make the sizes disagree.
//
// The local player's persona (net_gamertag) gets the masks in the folder.
// The game also asks for a partner's persona: it shows the partner's custom
// mask ([AO2Imports.AO3CustomLogo] AllowNonLocalUserGeneratedContent). That
// partner's masks come from the partner's game, through the presence service
// (coop_invite.cpp FetchMaskList / FetchMaskFile: straight, or over the
// OpenPortroid relay, which stores nothing). Nothing is kept on any server.
#include "mask_locker.h"
#include "coop_invite.h"
#include "log_files.h"

// clang-format off
#include <winsock2.h>
#include <ws2tcpip.h>
// clang-format on

#include <algorithm>
#include <bit>
#include <cctype>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/ppc.h>

namespace ao2::masks
{
  namespace
  {
    constexpr int kSlots = 5;
    constexpr size_t kMaxFile = 1024 * 1024; // a partner's file larger than this is not listed

    std::filesystem::path g_dir;

    // What the last listing of a persona gave (a get answers with exactly
    // those bytes): this player's own files, or a partner's names and sizes.
    struct Listed
    {
      std::shared_ptr<const std::vector<char>> bytes; // own files
      size_t size = 0;
    };
    std::mutex g_mutex;
    // lower-case persona -> "<name>|<FULL/THUMB>" -> file
    std::map<std::string, std::map<std::string, Listed>> g_listed;

    std::string Lower(std::string s)
    {
      std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
      return s;
    }

    void Log(const char *fmt, ...)
    {
      static std::mutex m;
      std::lock_guard lock(m);
      static FILE *f = ao2::OpenLogFile("mask_locker.log");
      if (!f)
      {
        return;
      }
      std::time_t now = std::time(nullptr);
      std::tm local = {};
      localtime_s(&local, &now);
      std::fprintf(f, "[%02d:%02d:%02d] ", local.tm_hour, local.tm_min, local.tm_sec);
      va_list args;
      va_start(args, fmt);
      std::vfprintf(f, fmt, args);
      va_end(args);
      std::fputc('\n', f);
      std::fflush(f);
    }

    std::string UrlDecode(const std::string &s)
    {
      std::string out;
      for (size_t i = 0; i < s.size(); ++i)
      {
        if (s[i] == '%' && i + 2 < s.size())
        {
          out += char(std::stoi(s.substr(i + 1, 2), nullptr, 16));
          i += 2;
        }
        else
        {
          out += s[i] == '+' ? ' ' : s[i];
        }
      }
      return out;
    }

    std::map<std::string, std::string> Query(const std::string &target)
    {
      std::map<std::string, std::string> q;
      size_t at = target.find('?');
      if (at == std::string::npos)
      {
        return q;
      }
      std::string rest = target.substr(at + 1);
      size_t pos = 0;
      while (pos <= rest.size())
      {
        size_t end = rest.find('&', pos);
        if (end == std::string::npos)
        {
          end = rest.size();
        }
        std::string pair = rest.substr(pos, end - pos);
        size_t eq = pair.find('=');
        if (eq != std::string::npos)
        {
          q[pair.substr(0, eq)] = UrlDecode(pair.substr(eq + 1));
        }
        pos = end + 1;
      }
      return q;
    }

    bool ReadFile(const std::filesystem::path &p, std::vector<char> *out)
    {
      std::ifstream f(p, std::ios::binary);
      if (!f)
      {
        return false;
      }
      out->assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
      return !out->empty();
    }

    bool LocalPersona(const std::string &pers)
    {
      std::string me = rex::cvar::GetFlagByName("net_gamertag");
      return me.empty() || _stricmp(me.c_str(), pers.c_str()) == 0;
    }

    // cmd=dir: two locker files per mask, the texture and the thumbnail.
    std::string Dir(const std::string &pers)
    {
      struct Entry
      {
        std::string name;
        bool thumb;
        int slot;
        Listed listed;
      };
      std::vector<Entry> entries;
      bool local = LocalPersona(pers);
      if (local)
      {
        for (File &f : ReadOwn())
        {
          entries.push_back({f.name, f.thumb, f.slot, {f.bytes, f.bytes->size()}});
        }
      }
      else if (std::vector<ao2::invite::MaskInfo> remote; ao2::invite::FetchMaskList(pers, &remote))
      {
        for (const auto &m : remote)
        {
          if (m.slot >= 0 && m.slot < kSlots && m.size > 0 && m.size <= kMaxFile)
          {
            entries.push_back({m.name, m.thumb, m.slot, {nullptr, m.size}});
          }
        }
      }
      std::string files;
      size_t bytes = 0;
      std::map<std::string, Listed> listed;
      for (const Entry &e : entries)
      {
        std::string desc = std::string(e.thumb ? "THUMB" : "FULL") + "|0|" + std::to_string(e.slot) + "|1";
        char line[512];
        std::snprintf(line, sizeof(line),
                      "<FILE name=\"%s\" desc=\"%s\" game=\"/eagames/AO2\" type=\"%s\" idnt=\"%d\" vers=\"1\" attr=\"0\" "
                      "size=\"%zu\" locs=\"1\" perm=\"1\" date=\"%lld\" />\n",
                      e.name.c_str(), desc.c_str(), desc.c_str(), e.slot * 2 + (e.thumb ? 2 : 1), e.listed.size,
                      static_cast<long long>(std::time(nullptr)));
        files += line;
        bytes += e.listed.size;
        listed[e.name + (e.thumb ? "|THUMB" : "|FULL")] = e.listed;
      }
      {
        std::lock_guard lock(g_mutex);
        g_listed[Lower(pers)] = std::move(listed);
      }
      char head[256];
      std::snprintf(head, sizeof(head),
                    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<LOCKER error=\"0\" game=\"/eagames/AO2\" pers=\"%s\" "
                    "numFiles=\"%zu\" maxFiles=\"%d\" numBytes=\"%zu\" maxBytes=\"2867200\">\n",
                    pers.c_str(), entries.size(), kSlots * 2, bytes);
      Log("dir pers=%s: %zu masks (%s)", pers.c_str(), entries.size() / 2,
          local ? rex::path_to_utf8(g_dir).c_str() : "the player's game");
      return head + files + "</LOCKER>\n";
    }

    bool Get(const std::map<std::string, std::string> &q, std::vector<char> *out)
    {
      auto value = [&](const char *k) {
        auto it = q.find(k);
        return it == q.end() ? std::string() : it->second;
      };
      std::string kind = value("type").rfind("THUMB", 0) == 0 ? "THUMB" : "FULL";
      std::string pers = value("pers"), name = value("name");
      Listed l;
      {
        std::lock_guard lock(g_mutex);
        auto p = g_listed.find(Lower(pers));
        auto it = p == g_listed.end() ? std::map<std::string, Listed>::iterator() : p->second.find(name + "|" + kind);
        if (p == g_listed.end() || it == p->second.end())
        {
          Log("get %s %s %s: not listed", pers.c_str(), name.c_str(), kind.c_str());
          return false;
        }
        l = it->second;
      }
      if (l.bytes)
      {
        *out = *l.bytes;
      }
      else if (!ao2::invite::FetchMaskFile(pers, name, kind == "THUMB", l.size, out))
      {
        Log("get %s %s %s: the player's game did not send it", pers.c_str(), name.c_str(), kind.c_str());
        return false;
      }
      Log("get %s %s %s: %zu bytes", pers.c_str(), name.c_str(), kind.c_str(), out->size());
      return true;
    }

    void Send(SOCKET c, int code, const char *type, const char *data, size_t size)
    {
      char head[256];
      int n = std::snprintf(head, sizeof(head),
                            "HTTP/1.0 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n",
                            code, code == 200 ? "OK" : "Not Found", type, size);
      send(c, head, n, 0);
      size_t sent = 0;
      while (sent < size)
      {
        int k = send(c, data + sent, int(std::min<size_t>(size - sent, 64 * 1024)), 0);
        if (k <= 0)
        {
          break;
        }
        sent += size_t(k);
      }
    }

    void Serve(SOCKET c)
    {
      std::string request;
      char buf[2048];
      while (request.find("\r\n\r\n") == std::string::npos && request.size() < 16 * 1024)
      {
        int n = recv(c, buf, sizeof(buf), 0);
        if (n <= 0)
        {
          break;
        }
        request.append(buf, size_t(n));
      }
      // "GET /fileupload/locker2.jsp?... HTTP/1.1"
      size_t sp1 = request.find(' '), sp2 = request.find(' ', sp1 + 1);
      std::string target = sp1 != std::string::npos && sp2 != std::string::npos ? request.substr(sp1 + 1, sp2 - sp1 - 1)
                                                                                : std::string();
      auto q = Query(target);
      std::string cmd = q.count("cmd") ? q["cmd"] : std::string();
      if (cmd == "dir")
      {
        std::string xml = Dir(q["pers"]);
        Send(c, 200, "text/xml", xml.data(), xml.size());
      }
      else if (std::vector<char> bytes; cmd == "get" && Get(q, &bytes))
      {
        Send(c, 200, "application/octet-stream", bytes.data(), bytes.size());
      }
      else
      {
        Log("404 %s", target.c_str());
        Send(c, 404, "text/plain", "", 0);
      }
      shutdown(c, SD_SEND);
      closesocket(c);
    }
  } // namespace

  std::vector<File> ReadOwn()
  {
    std::vector<File> out;
    for (int slot = 0; slot < kSlots && !g_dir.empty(); ++slot)
    {
      auto full_path = g_dir / ("custom_mask_" + std::to_string(slot + 1) + ".png");
      auto thumb_path = g_dir / ("custom_mask_" + std::to_string(slot + 1) + "_thumb.png");
      auto full = std::make_shared<std::vector<char>>();
      auto thumb = std::make_shared<std::vector<char>>();
      if (!ReadFile(full_path, full.get()))
      {
        continue;
      }
      if (!ReadFile(thumb_path, thumb.get()))
      {
        thumb = full; // no thumbnail: the texture stands in
      }
      // A new name for a changed file, so the game does not keep the old one.
      std::error_code ec;
      auto stamp = std::filesystem::last_write_time(full_path, ec).time_since_epoch().count();
      char name[64];
      std::snprintf(name, sizeof(name), "mask%d_%llx", slot + 1, static_cast<unsigned long long>(stamp) & 0xFFFFFFFFull);
      out.push_back({name, false, slot, full});
      out.push_back({name, true, slot, thumb});
    }
    return out;
  }

  namespace
  {
    // The game's cache of downloaded masks (cache:\, the utility drive):
    // AO2Logos.ini has a section per persona and kind, "[<persona>.full]" and
    // "[<persona>.thumbnail]", with "<slot>=<locker name>.ful" / ".tmb", the
    // files next to it. The character selection screen shows a custom mask
    // only from there (sub_82C936A0 -> sub_82C7F930), and only a download
    // that finished earlier put it there - none on the first visit, and the
    // old picture after the mask changed. So this player's masks are written
    // in at startup, before the game reads the ini; other personas' sections
    // (partners' masks the game cached) stay.
    void WriteGameCache(const std::filesystem::path &cache, const std::vector<File> &own)
    {
      std::string pers = rex::cvar::GetFlagByName("net_gamertag");
      if (cache.empty() || pers.empty())
      {
        return;
      }
      std::error_code ec;
      std::filesystem::create_directories(cache, ec);
      const std::string full = Lower("[" + pers + ".full]"), thumb = Lower("[" + pers + ".thumbnail]");

      // The ini without this persona's sections; the files those named go.
      std::string kept;
      {
        std::ifstream in(cache / "AO2Logos.ini", std::ios::binary);
        std::string line;
        bool mine = false;
        while (std::getline(in, line))
        {
          if (!line.empty() && line.back() == '\r')
          {
            line.pop_back();
          }
          if (!line.empty() && line.front() == '[')
          {
            mine = Lower(line) == full || Lower(line) == thumb;
          }
          if (mine)
          {
            size_t eq = line.find('=');
            if (eq != std::string::npos && line.find_first_of("/\\:", eq + 1) == std::string::npos)
            {
              std::filesystem::remove(cache / line.substr(eq + 1), ec);
            }
            continue;
          }
          if (!line.empty())
          {
            kept += line + "\r\n";
          }
        }
      }

      std::string sections[2];
      for (const File &f : own)
      {
        std::string file = f.name + (f.thumb ? ".tmb" : ".ful");
        std::ofstream out(cache / file, std::ios::binary | std::ios::trunc);
        out.write(f.bytes->data(), static_cast<std::streamsize>(f.bytes->size()));
        if (!out)
        {
          Log("ERROR: cannot write %s", rex::path_to_utf8(cache / file).c_str());
          continue;
        }
        sections[f.thumb ? 1 : 0] += std::to_string(f.slot) + "=" + file + "\r\n";
      }
      std::string ini = kept;
      if (!sections[0].empty())
      {
        ini += "[" + pers + ".full]\r\n" + sections[0];
      }
      if (!sections[1].empty())
      {
        ini += "[" + pers + ".thumbnail]\r\n" + sections[1];
      }
      std::ofstream out(cache / "AO2Logos.ini", std::ios::binary | std::ios::trunc);
      out << ini;
      Log("%zu masks of %s in the game's cache (%s)", own.size() / 2, pers.c_str(), rex::path_to_utf8(cache).c_str());
    }
  } // namespace

  void LogLine(const std::string &line)
  {
    Log("%s", line.c_str());
  }

  void Start(const std::filesystem::path &dir, const std::filesystem::path &game_cache)
  {
    g_dir = dir;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    WriteGameCache(game_cache, ReadOwn());
    WSADATA wsa = {};
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(kLockerPort);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (s == INVALID_SOCKET || bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) != 0 || listen(s, 8) != 0)
    {
      Log("ERROR: cannot listen on 127.0.0.1:%u (error %d)", kLockerPort, WSAGetLastError());
      if (s != INVALID_SOCKET)
      {
        closesocket(s);
      }
      return;
    }
    Log("custom masks from %s on 127.0.0.1:%u", rex::path_to_utf8(dir).c_str(), kLockerPort);
    std::thread([s]() {
      while (true)
      {
        SOCKET c = accept(s, nullptr, nullptr);
        if (c == INVALID_SOCKET)
        {
          Log("accept failed (error %d)", WSAGetLastError());
          break;
        }
        std::thread(Serve, c).detach();
      }
    }).detach();
  }
} // namespace ao2::masks

// A mask download's context. The logo manager queues a locker download
// (sub_82C88168, r8 = the context it was asked in, which reaches
// sub_82C92720 as r8 and sub_82C885C0 as r9) and its completion goes on -
// writing cache:\AO2Logos.ini and putting the texture on the model that
// asked - only when the game is still in that context: 1 in
// the front end (GEngine's map is AO3FrontEnd), 0 in a level. The character
// selection screen (sub_824DE3B0 -> sub_82C936A0) queues its custom masks with
// 0, so in the front end every such download was dropped: the screen kept the
// character's built-in mask and the cache never got the mask. A download
// queued in the front end is marked as the front end's; one that finishes
// after the level has loaded is still dropped.
namespace ao2::masks
{
  namespace
  {
    constexpr uint32_t kGEngine = 0x837B7DF4; // UEngine* (sub_82C885C0)
    constexpr uint32_t kMapUrl = 1132;        // the engine's map URL, an ANSI FString (sub_829ACFC8)

    uint32_t Load32(const uint8_t *base, uint32_t addr)
    {
      uint32_t v;
      std::memcpy(&v, base + addr, 4);
      return std::byteswap(v);
    }

    bool InFrontEnd(const uint8_t *base)
    {
      uint32_t engine = Load32(base, kGEngine);
      if (!engine)
      {
        return false;
      }
      uint32_t data = Load32(base, engine + kMapUrl), count = Load32(base, engine + kMapUrl + 4);
      if (!data || count == 0 || count > 1024)
      {
        return false;
      }
      std::string url(reinterpret_cast<const char *>(base + data), count);
      return url.find("AO3FrontEnd") != std::string::npos;
    }
  } // namespace
} // namespace ao2::masks

extern "C" REX_FUNC(__imp__sub_82C88168);
extern "C" REX_FUNC(sub_82C88168)
{
  if (ctx.r8.u32 == 0 && ao2::masks::InFrontEnd(base))
  {
    ao2::masks::Log("a mask download queued in the front end");
    ctx.r8.u64 = 1;
  }
  __imp__sub_82C88168(ctx, base);
}
