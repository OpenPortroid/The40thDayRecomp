// draw_trace.cpp - What a render-only frame of ao2_decouple changes.
//
// A render-only frame (decouple.cpp DrawOnly) should only draw the last
// simulated state. The viewport draw runs UnrealScript and the game's own
// camera, HUD and audio code, though, and whatever of the world it changes
// moves on more often than the simulation does (at 120 FPS and 60 steps/s:
// twice per step). With --ao2_decouple_trace=true every extra draw takes a
// copy of the objects whose class (or a superclass) has one of kWatched in
// its name before the draw and compares it afterwards; each changed word is
// named by the property at its offset (ue3_reflect.h Properties) and counted.
// decouple.log gets every property the first time it changes and the counts
// once a second. For finding causes, not for playing: it costs a few ms a
// draw.
#include "draw_trace.h"

#include <windows.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include <rex/cvar.h>

#include "guest_call.h"
#include "log_files.h"
#include "ue3_reflect.h"

REXCVAR_DEFINE_BOOL(ao2_decouple_trace, false, "Debug",
                    "ao2_decouple: log which object properties render-only frames change (decouple.log; slow)");

namespace
{
  using ao2::guest::LoadU32;

  constexpr uint32_t kClass = 52, kSuperField = 60;
  // Part of the name of the classes watched.
  constexpr const char *kWatched[] = {"Camera", "Controller", "Pawn",   "Weapon",  "Audio", "Sound",
                                      "Interp", "Matinee",    "Shake",  "Capture", "HUD",   "PIP",
                                      "Modifier", "Listener", "Recoil", "Aim",     "Inventory"};
  // Objects whose properties we have not found: this much of them.
  constexpr uint32_t kDefaultSize = 1024;
  constexpr uint32_t kMaxSize = 16384;
  constexpr DWORD kRebuildMs = 2000;

  struct ClassInfo
  {
    bool watched = false;
    std::string name;
    std::vector<ao2::ue3::Property> props; // by offset
    uint32_t size = 0;
  };

  struct Copy
  {
    uint32_t object;
    uint32_t cls;
    std::vector<uint8_t> bytes;
  };

  std::unordered_map<uint32_t, ClassInfo> g_classes;
  std::vector<uint32_t> g_objects;
  DWORD g_rebuilt = 0;
  std::vector<Copy> g_copies;
  std::map<std::string, uint32_t> g_counts; // "Class.Property" -> changes this second
  std::map<std::string, bool> g_seen;
  DWORD g_logged = 0;
  uint32_t g_draws = 0;

  void Log(const char *fmt, ...)
  {
    static FILE *f = ao2::OpenLogFile("decouple_trace.log");
    if (!f)
    {
      return;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(f, "[%02u:%02u:%02u.%03u] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list args;
    va_start(args, fmt);
    std::vfprintf(f, fmt, args);
    va_end(args);
    std::fputc('\n', f);
    std::fflush(f);
  }

  ClassInfo &Info(const uint8_t *base, uint32_t cls)
  {
    auto [it, added] = g_classes.try_emplace(cls);
    ClassInfo &info = it->second;
    if (!added)
    {
      return info;
    }
    info.name = ao2::ue3::ObjectName(base, cls);
    for (uint32_t c = cls, depth = 0; c && depth < 32 && !info.watched; c = LoadU32(base, c + kSuperField), ++depth)
    {
      if (!ao2::ue3::IsLive(base, c))
      {
        break;
      }
      std::string n = ao2::ue3::ObjectName(base, c);
      for (const char *w : kWatched)
      {
        info.watched = info.watched || n.find(w) != std::string::npos;
      }
    }
    if (info.watched)
    {
      info.props = ao2::ue3::Properties(base, cls);
      info.size = kDefaultSize;
      if (!info.props.empty())
      {
        info.size = std::min<uint32_t>(uint32_t(std::max(info.props.back().offset, 0)) + 64, kMaxSize);
      }
      Log("watching %s (%zu properties, %u bytes)", info.name.c_str(), info.props.size(), info.size);
    }
    return info;
  }

  void Rebuild(const uint8_t *base)
  {
    g_objects.clear();
    for (uint32_t i = 0, n = ao2::ue3::ObjectCount(base); i < n; ++i)
    {
      uint32_t o = ao2::ue3::ObjectAt(base, i);
      if (!o || !ao2::ue3::IsLive(base, o))
      {
        continue;
      }
      uint32_t cls = LoadU32(base, o + kClass);
      if (cls && Info(base, cls).watched)
      {
        g_objects.push_back(o);
      }
    }
    Log("%zu objects watched", g_objects.size());
  }

  std::string PropertyAt(const ClassInfo &info, uint32_t offset)
  {
    const ao2::ue3::Property *best = nullptr;
    for (const auto &p : info.props)
    {
      if (p.offset >= 0 && uint32_t(p.offset) <= offset)
      {
        best = &p;
      }
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "+%u", offset);
    return best ? best->owner + "." + best->name + "(" + buf + ")" : std::string(buf);
  }
} // namespace

namespace ao2::draw_trace
{
  void Before(const uint8_t *base)
  {
    if (!REXCVAR_GET(ao2_decouple_trace))
    {
      return;
    }
    DWORD now = GetTickCount();
    if (now - g_rebuilt > kRebuildMs || g_rebuilt == 0)
    {
      g_rebuilt = now;
      Rebuild(base);
    }
    g_copies.clear();
    for (uint32_t o : g_objects)
    {
      if (!ao2::ue3::IsLive(base, o))
      {
        continue;
      }
      uint32_t cls = LoadU32(base, o + kClass);
      auto it = g_classes.find(cls);
      if (it == g_classes.end() || !it->second.watched)
      {
        continue;
      }
      g_copies.push_back({o, cls, std::vector<uint8_t>(base + o, base + o + it->second.size)});
    }
  }

  void After(const uint8_t *base)
  {
    if (!REXCVAR_GET(ao2_decouple_trace))
    {
      return;
    }
    g_draws++;
    for (const Copy &c : g_copies)
    {
      const ClassInfo &info = g_classes[c.cls];
      std::string last;
      for (uint32_t off = 0; off + 4 <= c.bytes.size(); off += 4)
      {
        if (std::memcmp(c.bytes.data() + off, base + c.object + off, 4) == 0)
        {
          continue;
        }
        std::string key = info.name + " " + PropertyAt(info, off);
        // One count per property and object, not per word.
        std::string prop = key.substr(0, key.find('('));
        if (prop == last)
        {
          continue;
        }
        last = prop;
        g_counts[prop]++;
        if (!g_seen[prop])
        {
          g_seen[prop] = true;
          uint32_t was, now;
          std::memcpy(&was, c.bytes.data() + off, 4);
          std::memcpy(&now, base + c.object + off, 4);
          Log("changed by an extra draw: %s of %s (%08X -> %08X)", key.c_str(),
              ao2::ue3::ObjectName(base, c.object).c_str(), _byteswap_ulong(was), _byteswap_ulong(now));
        }
      }
    }
    DWORD now = GetTickCount();
    if (now - g_logged >= 1000)
    {
      g_logged = now;
      std::string line;
      for (auto &[k, n] : g_counts)
      {
        line += " | " + k + " " + std::to_string(n);
      }
      Log("%u extra draws%s", g_draws, line.c_str());
      g_counts.clear();
      g_draws = 0;
    }
  }
} // namespace ao2::draw_trace
