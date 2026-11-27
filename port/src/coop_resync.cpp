// coop_resync.cpp - Online co-op: a desync is corrected instead of ending the game.
//
// The lockstep (coop.h) only compares two checksums, and those show a desync
// long after its cause; 600 frames in a row that differ (sync object +328,
// counted at the end of sub_82C9C510) end the game. So:
//
// - Every kDigestPeriod lockstep frames, right before that frame's UWorld::Tick
//   (coop_checksum.cpp's hook, the same point of the frame on both machines),
//   the partner sends the host a hash of the characters of WorldInfo.PawnList
//   and of the game thread's rand() state (RSD).
// - A hash that differs, or the game's own count of differing frames, makes the
//   host pick a frame kLead ahead (RSS). Right before that frame's world tick
//   the host packs the same state and sends it (RSB); the partner waits there
//   for it and applies it. The wait stalls the lockstep for the moment it takes,
//   which is what makes the two states the same state: neither has simulated
//   past that frame's start. A partner that got RSS too late says so (RSN) and
//   the host picks another frame; missing parts are asked for again (RSA,
//   answered on the network thread, the host may be stalled by then).
// - Objects are matched by name: their addresses differ between the machines
//   (coop_teleport.cpp), so memory cannot be copied as it is. A character moved
//   goes through UWorld::FarMoveActor, then gets the exact words.
//
// What is corrected: Location, Rotation, Velocity, Acceleration, DesiredRotation,
// Physics, looking and aiming rotation and Health of living characters, Location,
// Rotation and the aiming and looking actions of their controllers, rand(). What is
// not: anything native (animation nodes, bones, rigid bodies), projectiles, doors,
// Kismet, the camera actors (it takes a second correction after a move: the move
// turns the view, the second puts it back). A character
// only one machine has, or dead on one machine only, cannot be corrected: both
// leave it out of the hash from then on (RSX) and resync.log names it.
//
// A correction alone does not hold: random animations and the delays of the
// level's sound scripts take rand() numbers too, and what they had picked while
// rand() differed stays different, so the next number is taken on another frame
// and rand() splits again within a few frames. Nodes moved over by hand did not
// stop it. So in a network game those take their numbers from two streams of
// their own (the hooks at the end of this file): they cannot move the numbers the
// game itself takes. The streams go with a correction but are not in the hash:
// a different idle animation is no desync.
//
// The count of differing frames is held below the limit while corrections go on
// (at most kMaxHolds times since the last one); without them the game ends as it
// always did. --ao2_coop_resync=false turns off recovery. A file desync.txt in
// the working folder with 0 to 3 (the console is off in a network game; the
// debug menu's button is 0) breaks this machine's state for a test: 0 own
// character's place, 1 rand(), 2 own character's speed, 3 the two streams.
#include "coop.h"
#include "coop_invite.h"
#include "decouple.h"
#include "guest_call.h"
#include "log_files.h"
#include "ue3_reflect.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <rex/cvar.h>

REXCVAR_DEFINE_BOOL(ao2_coop_resync, true, "Online",
                    "Online co-op: a desync is corrected from the host's state instead of ending the game");

namespace
{
  constexpr uint32_t kWorld = 0x837BCE50; // GWorld
  constexpr uint32_t kFarMoveActor = 0x829F8AF0;
  constexpr uint32_t kFrameSync = 0x837BD7CC;
  constexpr uint32_t kDifferingFrames = 328; // sync object: frames in a row whose checksums differ
  constexpr uint32_t kDigestPeriod = 60;     // lockstep frames between the hashes
  constexpr uint32_t kFirstFrame = 120;      // of a level: nothing before it
  constexpr uint32_t kLead = 45;             // lockstep frames from the decision to the correction
  constexpr uint32_t kMinGap = 180;          // lockstep frames between corrections
  constexpr uint32_t kReportDiffering = 30;  // the game's count that asks for a correction by itself
  constexpr uint32_t kHoldAt = 500;          // the game's limit is 600
  constexpr uint32_t kMaxHolds = 4;
  constexpr size_t kPartBytes = 600;         // of the state in one packet (twice that as hex)
  constexpr auto kWait = std::chrono::milliseconds(1500);
  constexpr auto kAskAgain = std::chrono::milliseconds(100);

  using ao2::guest::LoadU32;
  using ao2::guest::StoreU32;

  std::mutex g_mutex;
  std::map<uint32_t, uint64_t> g_partner_hashes; // host: RSD, g_mutex
  uint32_t g_scheduled = 0;                      // frame of the next correction, g_mutex
  bool g_late = false;                           // host: the partner missed it, g_mutex
  std::set<std::string> g_left_out;              // g_mutex
  uint32_t g_out_frame = 0;                      // host: the state last sent, g_mutex
  std::vector<std::string> g_out_parts;          // as hex, g_mutex
  uint32_t g_in_frame = 0;                       // partner: the state being received, g_mutex
  std::vector<std::string> g_in_parts;           // g_mutex
  std::string g_status;                          // g_mutex

  // Game thread only.
  std::map<uint32_t, uint64_t> g_own_hashes;
  uint32_t g_last_frame = 0, g_next_allowed = 0, g_holds = 0, g_hash_frame = 0;
  uint32_t g_corrections = 0;
  std::atomic<int> g_test{-1};

  void Log(const char *fmt, ...)
  {
    static FILE *f = ao2::OpenLogFile("resync.log");
    char line[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    if (f)
    {
      std::fprintf(f, "%s\n", line);
      std::fflush(f);
    }
    std::lock_guard lock(g_mutex);
    g_status = line;
  }

  struct Field
  {
    const char *cls, *prop;
    uint32_t words; // 0 = a byte, carried as a word
    int32_t offset;
    int32_t add = 0;    // into the property
    uint32_t owner = 0; // the class `cls`: an object of another class has zeros instead
  };
  // Of a living character, Location (first) and Health (apart) besides.
  Field g_pawn_fields[] = {
      {"Actor", "Rotation", 3, -2},     {"Actor", "Velocity", 3, -2},        {"Actor", "Acceleration", 3, -2},
      {"Actor", "DesiredRotation", 3, -2}, {"Actor", "Physics", 0, -2},
      {"AO2Character", "AbsoluteLookingRotation", 3, -2}, {"AO2Character", "AbsoluteAimingRotation", 3, -2},
  };
  // PlayerActions: Aiming and Looking, their Location and Rotation. The looking
  // Rotation is what the controller's Rotation is made from every frame.
  Field g_controller_fields[] = {{"Actor", "Location", 3, -2},
                                 {"Actor", "Rotation", 3, -2},
                                 {"AO2PlayerController", "Actions", 6, -2, 16},
                                 {"AO2PlayerController", "Actions", 6, -2, 56}};

  struct Offsets
  {
    int32_t world_info = -1, pawn_list = -1, next_pawn = -1, location = -1, health = -1, controller = -1;
    uint32_t pawn_words = 0, controller_words = 0;
    bool ok = false;
  };

  // Declared by this class or a superclass: the native half of these classes does
  // not answer to PropertyOffset.
  int32_t FieldOffset(const uint8_t *base, const Field &f)
  {
    uint32_t cls = ao2::ue3::FindClass(base, f.cls);
    for (const ao2::ue3::Property &p : cls ? ao2::ue3::Properties(base, cls) : std::vector<ao2::ue3::Property>{})
    {
      if (p.name == f.prop)
      {
        return p.offset + f.add;
      }
    }
    return -1;
  }

  // Again with every level: the game's classes may not be loaded before one.
  bool g_offsets_known = false;

  const Offsets &Get(const uint8_t *base)
  {
    static Offsets o;
    if (!g_offsets_known)
    {
      g_offsets_known = true;
      o = Offsets{};
      o.world_info = ao2::ue3::PropertyOffset(base, "Actor", "WorldInfo");
      o.pawn_list = ao2::ue3::PropertyOffset(base, "WorldInfo", "PawnList");
      o.next_pawn = ao2::ue3::PropertyOffset(base, "Pawn", "NextPawn");
      o.location = ao2::ue3::PropertyOffset(base, "Actor", "Location");
      o.health = ao2::ue3::PropertyOffset(base, "Pawn", "Health");
      o.controller = ao2::ue3::PropertyOffset(base, "Pawn", "Controller");
      for (Field &f : g_pawn_fields)
      {
        f.offset = FieldOffset(base, f);
        f.owner = ao2::ue3::FindClass(base, f.cls);
        o.pawn_words += f.offset < 0 ? 0 : std::max(f.words, 1u);
        Log("# %s.%s at %d", f.cls, f.prop, f.offset);
      }
      for (Field &f : g_controller_fields)
      {
        f.offset = FieldOffset(base, f);
        f.owner = ao2::ue3::FindClass(base, f.cls);
        o.controller_words += f.offset < 0 ? 0 : f.words;
        Log("# controller: %s.%s at %d", f.cls, f.prop, f.offset);
      }
      o.ok = o.world_info >= 0 && o.pawn_list >= 0 && o.next_pawn >= 0 && o.location >= 0 && o.health >= 0 &&
             o.controller >= 0;
      Log("# WorldInfo %d PawnList %d NextPawn %d Location %d Health %d Controller %d: %s", o.world_info, o.pawn_list,
          o.next_pawn, o.location, o.health, o.controller, o.ok ? "ok" : "NOT FOUND, corrections off");
    }
    return o;
  }

  // The characters by name (the same on both machines).
  std::map<std::string, uint32_t> Pawns(const uint8_t *base, const Offsets &o)
  {
    std::map<std::string, uint32_t> out;
    uint32_t local = ao2::guest::LocalController(base);
    if (!ao2::ue3::IsLive(base, local))
    {
      return out;
    }
    uint32_t info = LoadU32(base, local + uint32_t(o.world_info));
    if (!ao2::ue3::IsLive(base, info))
    {
      return out;
    }
    uint32_t pawn = LoadU32(base, info + uint32_t(o.pawn_list));
    for (int n = 0; pawn && n < 1024 && ao2::ue3::IsLive(base, pawn); ++n)
    {
      out[ao2::ue3::ObjectName(base, pawn)] = pawn;
      pawn = LoadU32(base, pawn + uint32_t(o.next_pawn));
    }
    return out;
  }

  void PutU32(std::vector<uint8_t> &out, uint32_t v)
  {
    for (int shift = 24; shift >= 0; shift -= 8)
    {
      out.push_back(uint8_t(v >> shift));
    }
  }

  // Rand streams of their own for what only looks and sounds: see the hooks at
  // the end of this file. Same start on both machines, again with every level.
  constexpr uint32_t kCosmeticStart[2] = {0x2F6E2B1Du, 0x7C159E3Bu};
  uint32_t g_cosmetic[2] = {kCosmeticStart[0], kCosmeticStart[1]};
  std::atomic<std::thread::id> g_tick_thread;
  thread_local int t_cosmetic = -1;

  uint32_t RandState(const PPCContext &ctx, const uint8_t *base, uint32_t *at = nullptr)
  {
    uint32_t tls = ctx.r13.u32 ? LoadU32(base, ctx.r13.u32) : 0;
    if (at)
    {
      *at = tls ? tls + 4 : 0;
    }
    return tls ? LoadU32(base, tls + 4) : 0;
  }

  // What only goes with a correction, out of the hash: where the character aims
  // follows its bones, which are not corrected, so it stays a little different.
  bool OnlyCarried(const Field &f)
  {
    return std::strcmp(f.cls, "Actor") != 0;
  }

  void PutField(std::vector<uint8_t> &out, const uint8_t *base, uint32_t object, const Field &f, bool carried)
  {
    if (f.offset < 0 || (OnlyCarried(f) && !carried))
    {
      return;
    }
    if (f.owner && !ao2::ue3::IsA(base, object, f.owner))
    {
      for (uint32_t i = 0; i < std::max(f.words, 1u); ++i)
      {
        PutU32(out, 0);
      }
      return;
    }
    uint32_t at = object + uint32_t(f.offset);
    if (f.words == 0)
    {
      PutU32(out, base[at]);
    }
    for (uint32_t i = 0; i < f.words; ++i)
    {
      PutU32(out, LoadU32(base, at + i * 4));
    }
  }

  // rand(), with_streams the streams of the animations and sounds, then per
  // character (by name): name, health, and if alive its place, fields, whether
  // it has a controller and that one's fields. The hash is without the streams:
  // only what the checksums and the game see asks for a correction.
  std::vector<uint8_t> PackState(const PPCContext &ctx, const uint8_t *base, const Offsets &o,
                                 const std::set<std::string> *left_out, bool with_streams)
  {
    std::vector<uint8_t> out;
    PutU32(out, RandState(ctx, base));
    if (with_streams)
    {
      PutU32(out, g_cosmetic[0]);
      PutU32(out, g_cosmetic[1]);
    }
    for (const auto &[name, pawn] : Pawns(base, o))
    {
      if (left_out && left_out->count(name))
      {
        continue;
      }
      out.push_back(uint8_t(std::min<size_t>(name.size(), 255)));
      out.insert(out.end(), name.begin(), name.begin() + std::min<size_t>(name.size(), 255));
      uint32_t health = LoadU32(base, pawn + uint32_t(o.health));
      PutU32(out, health);
      if (int32_t(health) <= 0)
      {
        continue; // a corpse is a rigid body; what it does is not corrected
      }
      for (uint32_t i = 0; i < 3; ++i)
      {
        PutU32(out, LoadU32(base, pawn + uint32_t(o.location) + i * 4));
      }
      for (const Field &f : g_pawn_fields)
      {
        PutField(out, base, pawn, f, with_streams);
      }
      uint32_t controller = LoadU32(base, pawn + uint32_t(o.controller));
      bool has = controller && ao2::ue3::IsLive(base, controller);
      out.push_back(has);
      if (has)
      {
        for (const Field &f : g_controller_fields)
        {
          PutField(out, base, controller, f, with_streams);
        }
      }
    }
    return out;
  }

  uint64_t HashOf(const std::vector<uint8_t> &bytes)
  {
    uint64_t h = 0xCBF29CE484222325ull;
    for (uint8_t b : bytes)
    {
      h = (h ^ b) * 0x100000001B3ull;
    }
    return h;
  }

  std::string ToHex(const uint8_t *data, size_t n)
  {
    static const char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i)
    {
      out += kDigits[data[i] >> 4];
      out += kDigits[data[i] & 15];
    }
    return out;
  }

  bool FromHex(const std::string &text, std::vector<uint8_t> &out)
  {
    auto digit = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
    if (text.size() % 2)
    {
      return false;
    }
    for (size_t i = 0; i < text.size(); i += 2)
    {
      int hi = digit(text[i]), lo = digit(text[i + 1]);
      if (hi < 0 || lo < 0)
      {
        return false;
      }
      out.push_back(uint8_t(hi << 4 | lo));
    }
    return true;
  }

  void SendPart(uint32_t frame, size_t index, size_t count, const std::string &hex)
  {
    ao2::invite::SendResync("RSB", frame, std::to_string(index) + "/" + std::to_string(count), hex);
  }

  // Host, right before the frame's world tick.
  void SendState(const PPCContext &ctx, const uint8_t *base, const Offsets &o, uint32_t frame)
  {
    std::vector<uint8_t> state = PackState(ctx, base, o, nullptr, true);
    std::vector<std::string> parts;
    for (size_t at = 0; at < state.size(); at += kPartBytes)
    {
      parts.push_back(ToHex(state.data() + at, std::min(kPartBytes, state.size() - at)));
    }
    {
      std::lock_guard lock(g_mutex);
      g_out_frame = frame;
      g_out_parts = parts;
    }
    for (size_t i = 0; i < parts.size(); ++i)
    {
      SendPart(frame, i, parts.size(), parts[i]);
    }
    g_holds = 0;
    Log("frame %u: correction %u, sent the state (%zu bytes, %zu packets)", frame, ++g_corrections, state.size(),
        parts.size());
  }

  // Partner, the state for this frame in hand.
  void ApplyState(PPCContext &ctx, uint8_t *base, const Offsets &o, uint32_t frame, const std::vector<uint8_t> &state)
  {
    size_t at = 0;
    bool bad = false;
    auto u32 = [&]() -> uint32_t {
      if (at + 4 > state.size())
      {
        bad = true;
        return 0;
      }
      uint32_t v = uint32_t(state[at]) << 24 | uint32_t(state[at + 1]) << 16 | uint32_t(state[at + 2]) << 8 | state[at + 3];
      at += 4;
      return v;
    };
    uint32_t rand_at = 0;
    uint32_t rand_was = RandState(ctx, base, &rand_at), rand_now = u32();
    uint32_t cosmetic[2];
    cosmetic[0] = u32();
    cosmetic[1] = u32();
    auto pawns = Pawns(base, o);
    std::vector<std::string> left_out;
    uint32_t world = LoadU32(base, kWorld);
    uint32_t moved = 0, changed = 0;
    while (at < state.size() && !bad)
    {
      size_t length = state[at++];
      if (at + length > state.size())
      {
        bad = true;
        break;
      }
      std::string name(state.begin() + at, state.begin() + at + length);
      at += length;
      int32_t health = int32_t(u32());
      std::vector<uint32_t> location, fields, controller_words;
      bool has_controller = false;
      if (health > 0)
      {
        for (int i = 0; i < 3; ++i)
        {
          location.push_back(u32());
        }
        for (uint32_t i = 0; i < o.pawn_words; ++i)
        {
          fields.push_back(u32());
        }
        has_controller = at < state.size() && state[at++];
        if (has_controller)
        {
          for (uint32_t i = 0; i < o.controller_words; ++i)
          {
            controller_words.push_back(u32());
          }
        }
      }
      if (bad)
      {
        break;
      }
      auto it = pawns.find(name);
      if (it == pawns.end())
      {
        Log("frame %u: %s - only the host has it", frame, name.c_str());
        left_out.push_back(name);
        continue;
      }
      uint32_t pawn = it->second;
      pawns.erase(it);
      int32_t own_health = int32_t(LoadU32(base, pawn + uint32_t(o.health)));
      if ((health > 0) != (own_health > 0))
      {
        Log("frame %u: %s - health %d, the host's %d: dead on one machine only", frame, name.c_str(), own_health, health);
        left_out.push_back(name);
        continue;
      }
      if (health <= 0)
      {
        continue;
      }
      if (own_health != health)
      {
        StoreU32(base, pawn + uint32_t(o.health), uint32_t(health));
        ++changed;
      }
      bool differs = false;
      for (uint32_t i = 0; i < 3; ++i)
      {
        differs |= LoadU32(base, pawn + uint32_t(o.location) + i * 4) != location[i];
      }
      if (differs && world)
      {
        uint32_t stack = ao2::guest::ScratchStack(ctx);
        uint32_t dest = stack + 256;
        Log("frame %u: %s moved: %08X %08X %08X to %08X %08X %08X", frame, name.c_str(),
            LoadU32(base, pawn + uint32_t(o.location)), LoadU32(base, pawn + uint32_t(o.location) + 4),
            LoadU32(base, pawn + uint32_t(o.location) + 8), location[0], location[1], location[2]);
        for (uint32_t i = 0; i < 3; ++i)
        {
          StoreU32(base, dest + i * 4, location[i]);
        }
        PPCContext keep = ctx;
        ctx.r7.u64 = 1; // no check: the host's place is right whatever is there here
        ctx.r8.u64 = 0;
        ao2::guest::Call(ctx, base, kFarMoveActor, stack, world, pawn, dest, 0, 1);
        ctx = keep;
        for (uint32_t i = 0; i < 3; ++i)
        {
          StoreU32(base, pawn + uint32_t(o.location) + i * 4, location[i]);
        }
        ++moved;
      }
      // After the move: moving a character turns what looks at it.
      size_t next = 0;
      bool pawn_changed = false;
      for (const Field &f : g_pawn_fields)
      {
        if (f.offset < 0)
        {
          continue;
        }
        if (f.owner && !ao2::ue3::IsA(base, pawn, f.owner))
        {
          next += std::max(f.words, 1u);
          continue;
        }
        uint32_t field_at = pawn + uint32_t(f.offset);
        if (f.words == 0)
        {
          pawn_changed |= base[field_at] != uint8_t(fields[next]);
          base[field_at] = uint8_t(fields[next++]);
        }
        for (uint32_t i = 0; i < f.words; ++i)
        {
          pawn_changed |= LoadU32(base, field_at + i * 4) != fields[next];
          StoreU32(base, field_at + i * 4, fields[next++]);
        }
      }
      changed += pawn_changed;
      uint32_t controller = LoadU32(base, pawn + uint32_t(o.controller));
      if (has_controller && controller && ao2::ue3::IsLive(base, controller))
      {
        next = 0;
        for (const Field &f : g_controller_fields)
        {
          if (f.offset >= 0 && f.owner && !ao2::ue3::IsA(base, controller, f.owner))
          {
            next += f.words;
            continue;
          }
          for (uint32_t i = 0; f.offset >= 0 && i < f.words; ++i)
          {
            StoreU32(base, controller + uint32_t(f.offset) + i * 4, controller_words[next++]);
          }
        }
      }
    }
    for (const auto &[name, pawn] : pawns)
    {
      Log("frame %u: %s - only this machine has it", frame, name.c_str());
      left_out.push_back(name);
    }
    if (rand_at && !bad)
    {
      StoreU32(base, rand_at, rand_now);
      g_cosmetic[0] = cosmetic[0];
      g_cosmetic[1] = cosmetic[1];
    }
    std::string list;
    {
      std::lock_guard lock(g_mutex);
      for (const std::string &name : left_out)
      {
        g_left_out.insert(name);
        list += (list.empty() ? "" : ",") + name;
      }
    }
    if (!list.empty())
    {
      ao2::invite::SendResync("RSX", frame, list.substr(0, 1200), "");
    }
    g_holds = 0;
    Log("frame %u: correction %u applied%s: %u moved, %u changed, %zu left out, rand %08X to %08X", frame, ++g_corrections,
        bad ? " (BAD STATE, cut short)" : "", moved, changed, left_out.size(), rand_was, rand_now);
  }

  // Partner: waits for the state of this frame. The lockstep stalls meanwhile.
  void ReceiveState(PPCContext &ctx, uint8_t *base, const Offsets &o, uint32_t frame)
  {
    auto start = std::chrono::steady_clock::now();
    auto asked = start;
    while (true)
    {
      std::string missing;
      std::vector<uint8_t> state;
      bool complete = false;
      {
        std::lock_guard lock(g_mutex);
        if (g_in_frame == frame && !g_in_parts.empty())
        {
          complete = true;
          for (size_t i = 0; i < g_in_parts.size(); ++i)
          {
            if (g_in_parts[i].empty())
            {
              complete = false;
              missing += std::to_string(i) + ",";
            }
          }
          if (complete)
          {
            for (const std::string &part : g_in_parts)
            {
              complete = complete && FromHex(part, state);
            }
          }
        }
      }
      if (complete)
      {
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        Log("frame %u: the state came after %lld ms", frame, (long long)ms.count());
        ApplyState(ctx, base, o, frame, state);
        return;
      }
      auto now = std::chrono::steady_clock::now();
      if (now - start > kWait)
      {
        Log("frame %u: no state from the host, not corrected", frame);
        return;
      }
      if (now - asked > kAskAgain)
      {
        asked = now;
        ao2::invite::SendResync("RSA", frame, missing, "");
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  void Reset()
  {
    g_own_hashes.clear();
    g_next_allowed = g_holds = g_hash_frame = 0;
    std::lock_guard lock(g_mutex);
    g_partner_hashes.clear();
    g_left_out.clear();
    g_scheduled = 0;
    g_late = false;
    g_in_frame = g_out_frame = 0;
  }

  // A test: this machine's state goes wrong.
  void BreakState(PPCContext &ctx, uint8_t *base, const Offsets &o, int kind, uint32_t frame)
  {
    uint32_t controller = ao2::guest::LocalController(base);
    int32_t pawn_offset = ao2::ue3::PropertyOffset(base, "Controller", "Pawn");
    uint32_t pawn = pawn_offset >= 0 && controller ? LoadU32(base, controller + uint32_t(pawn_offset)) : 0;
    if (kind == 1)
    {
      uint32_t at = 0;
      uint32_t state = RandState(ctx, base, &at);
      if (at)
      {
        StoreU32(base, at, state ^ 0x5A5A5A5A);
      }
      Log("frame %u: TEST rand() changed here", frame);
    }
    else if (kind == 3)
    {
      g_cosmetic[0] ^= 0x5A5A5A5A;
      g_cosmetic[1] ^= 0x5A5A5A5A;
      Log("frame %u: TEST the rand() of animations and sounds changed here", frame);
    }
    else if (pawn && ao2::ue3::IsLive(base, pawn))
    {
      int32_t velocity = ao2::ue3::PropertyOffset(base, "Actor", "Velocity");
      if (kind == 2 && velocity >= 0)
      {
        StoreU32(base, pawn + uint32_t(velocity), LoadU32(base, pawn + uint32_t(velocity)) ^ 1);
        Log("frame %u: TEST own character's speed changed here (a last bit)", frame);
      }
      else
      {
        // Through the engine: a word written to Location alone the next world
        // tick mostly puts back.
        uint32_t at = pawn + uint32_t(o.location);
        uint32_t stack = ao2::guest::ScratchStack(ctx);
        uint32_t dest = stack + 256;
        StoreU32(base, dest, std::bit_cast<uint32_t>(std::bit_cast<float>(LoadU32(base, at)) + 100.0f));
        StoreU32(base, dest + 4, LoadU32(base, at + 4));
        StoreU32(base, dest + 8, LoadU32(base, at + 8));
        PPCContext keep = ctx;
        ctx.r7.u64 = 1;
        ctx.r8.u64 = 0;
        ao2::guest::Call(ctx, base, kFarMoveActor, stack, LoadU32(base, kWorld), pawn, dest, 0, 1);
        ctx = keep;
        Log("frame %u: TEST own character moved here", frame);
      }
    }
  }
} // namespace

// Takes a function's rand() numbers from a stream of its own, in a network
// game on the thread of the world tick. What only looks or sounds differently
// then cannot move the numbers the game itself takes.
template <typename F> static void WithCosmeticRand(int stream, PPCContext &ctx, uint8_t *base, F call)
{
  uint32_t at = 0;
  // DrawOnly already restores the guest RNG. Leave the simulation's cosmetic
  // stream untouched when the number of extra draws can differ across peers.
  if (t_cosmetic == stream || ao2::decouple::InExtraDraw() || !ao2::coop::InNetworkGame(base) ||
      std::this_thread::get_id() != g_tick_thread.load())
  {
    call();
    return;
  }
  uint32_t game = RandState(ctx, base, &at);
  if (!at)
  {
    call();
    return;
  }
  int outer = t_cosmetic;
  StoreU32(base, at, g_cosmetic[stream]);
  t_cosmetic = stream;
  call();
  t_cosmetic = outer;
  g_cosmetic[stream] = LoadU32(base, at);
  StoreU32(base, at, game);
}

// AnimNodeRandom::PlayPendingAnimation: the next random animation and its rate.
extern "C" REX_FUNC(__imp__sub_828C8FB8);
extern "C" REX_FUNC(sub_828C8FB8)
{
  WithCosmeticRand(0, ctx, base, [&] { __imp__sub_828C8FB8(ctx, base); });
}
// TCAnimRandomSequence: the sequence it plays next.
extern "C" REX_FUNC(__imp__sub_82E0DD88);
extern "C" REX_FUNC(sub_82E0DD88)
{
  WithCosmeticRand(0, ctx, base, [&] { __imp__sub_82E0DD88(ctx, base); });
}
// SeqVar_RandomFloat: what the delays of the sound scripts read, every frame.
extern "C" REX_FUNC(__imp__sub_82A9ABB0);
extern "C" REX_FUNC(sub_82A9ABB0)
{
  WithCosmeticRand(1, ctx, base, [&] { __imp__sub_82A9ABB0(ctx, base); });
}
// SeqAct_AkPostEvent::Activated.
extern "C" REX_FUNC(__imp__sub_82E1BE78);
extern "C" REX_FUNC(sub_82E1BE78)
{
  WithCosmeticRand(1, ctx, base, [&] { __imp__sub_82E1BE78(ctx, base); });
}
// SeqAct_RandomSwitch::Activated.
extern "C" REX_FUNC(__imp__sub_82AA7FB8);
extern "C" REX_FUNC(sub_82AA7FB8)
{
  WithCosmeticRand(1, ctx, base, [&] { __imp__sub_82AA7FB8(ctx, base); });
}

namespace ao2::coop
{
  bool RandIsCosmetic()
  {
    return t_cosmetic >= 0;
  }

  void RequestTestDesync(int kind)
  {
    g_test = kind;
  }

  std::string ResyncStatus()
  {
    std::lock_guard lock(g_mutex);
    return g_status;
  }

  void ResyncPacket(const std::string &type, uint32_t frame, const std::string &a, const std::string &b)
  {
    std::lock_guard lock(g_mutex);
    if (type == "RSD")
    {
      if (g_partner_hashes.size() < 64)
      {
        g_partner_hashes[frame] = std::strtoull(a.c_str(), nullptr, 16);
      }
    }
    else if (type == "RSS")
    {
      g_scheduled = frame;
    }
    else if (type == "RSN")
    {
      g_late = true;
    }
    else if (type == "RSX")
    {
      size_t start = 0;
      while (start < a.size())
      {
        size_t end = std::min(a.find(',', start), a.size());
        g_left_out.insert(a.substr(start, end - start));
        start = end + 1;
      }
    }
    else if (type == "RSB")
    {
      size_t slash = a.find('/');
      size_t index = std::strtoul(a.c_str(), nullptr, 10);
      size_t count = slash == std::string::npos ? 0 : std::strtoul(a.c_str() + slash + 1, nullptr, 10);
      if (count == 0 || count > 256 || index >= count)
      {
        return;
      }
      if (g_in_frame != frame || g_in_parts.size() != count)
      {
        g_in_frame = frame;
        g_in_parts.assign(count, "");
      }
      g_in_parts[index] = b;
    }
    else if (type == "RSA" && frame == g_out_frame && !g_out_parts.empty())
    {
      // The network thread: the host's game may be stalled by the partner.
      std::vector<std::pair<size_t, std::string>> resend;
      for (size_t i = 0; i < g_out_parts.size(); ++i)
      {
        if (a.empty() || (',' + a).find(',' + std::to_string(i) + ',') != std::string::npos)
        {
          resend.emplace_back(i, g_out_parts[i]);
        }
      }
      size_t count = g_out_parts.size();
      g_mutex.unlock();
      for (const auto &[i, hex] : resend)
      {
        SendPart(frame, i, count, hex);
      }
      g_mutex.lock();
    }
  }

  void ResyncBeforeSyncTick(uint8_t *base)
  {
    if (!REXCVAR_GET(ao2_coop_resync) || !InNetworkGame(base))
    {
      return;
    }
    uint32_t sync = Load32(base, kFrameSync);
    uint32_t differing = sync ? Load32(base, sync + kDifferingFrames) : 0;
    uint32_t frame = sync ? Load32(base, sync + 96) : 0;
    if (differing >= kHoldAt && g_holds < kMaxHolds)
    {
      StoreU32(base, sync + kDifferingFrames, 0);
      Log("frame %u: %u differing frames, the game kept going (%u of %u)", frame, differing, ++g_holds, kMaxHolds);
    }
  }

  void ResyncBeforeWorldTick(PPCContext &ctx, uint8_t *base)
  {
    // The cosmetic random streams are part of lockstep. Turning off recovery
    // for a diagnostic run must not change which stream the game consumes.
    g_tick_thread = std::this_thread::get_id();
    if (!InNetworkGame(base))
    {
      if (g_last_frame)
      {
        g_last_frame = 0;
        g_cosmetic[0] = kCosmeticStart[0];
        g_cosmetic[1] = kCosmeticStart[1];
        Reset();
      }
      return;
    }
    uint32_t frame = SyncFrame(base);
    if (frame == 0xFFFFFFFF)
    {
      return;
    }
    if (frame < g_last_frame)
    {
      Log("frame %u: a new level (was on %u)", frame, g_last_frame);
      g_offsets_known = false;
      g_cosmetic[0] = kCosmeticStart[0];
      g_cosmetic[1] = kCosmeticStart[1];
      Reset();
    }
    g_last_frame = frame;
    if (!REXCVAR_GET(ao2_coop_resync) || frame < kFirstFrame)
    {
      return;
    }
    const Offsets &o = Get(base);
    if (!o.ok)
    {
      return;
    }
    if (frame % 30 == 0)
    {
      if (FILE *f = std::fopen("desync.txt", "rb"))
      {
        int kind = -1;
        if (std::fscanf(f, "%d", &kind) == 1)
        {
          g_test = kind;
        }
        std::fclose(f);
        std::remove("desync.txt");
      }
    }
    int test = g_test.exchange(-1);
    if (test >= 0)
    {
      BreakState(ctx, base, o, test, frame);
    }
    bool host = ao2::invite::HostingGame();

    if (frame % kDigestPeriod == 0 && frame != g_hash_frame)
    {
      g_hash_frame = frame;
      std::set<std::string> left_out;
      {
        std::lock_guard lock(g_mutex);
        left_out = g_left_out;
      }
      uint64_t hash = HashOf(PackState(ctx, base, o, &left_out, false));
      if (host)
      {
        g_own_hashes[frame] = hash;
      }
      else
      {
        char text[32];
        std::snprintf(text, sizeof(text), "%016llx", (unsigned long long)hash);
        ao2::invite::SendResync("RSD", frame, text, "");
      }
    }

    uint32_t scheduled = 0;
    bool late = false;
    if (host)
    {
      bool differ = false;
      uint32_t differ_frame = 0;
      {
        std::lock_guard lock(g_mutex);
        for (auto it = g_partner_hashes.begin(); it != g_partner_hashes.end();)
        {
          auto own = g_own_hashes.find(it->first);
          if (it->first + 4 * kDigestPeriod < frame)
          {
            it = g_partner_hashes.erase(it);
          }
          else if (own != g_own_hashes.end())
          {
            if (own->second != it->second)
            {
              differ = true;
              differ_frame = it->first;
            }
            it = g_partner_hashes.erase(it);
          }
          else
          {
            ++it;
          }
        }
        late = g_late;
        g_late = false;
        scheduled = g_scheduled;
      }
      std::erase_if(g_own_hashes, [&](const auto &entry) { return entry.first + 4 * kDigestPeriod < frame; });
      uint32_t sync = Load32(base, kFrameSync);
      bool game_differs = sync && Load32(base, sync + kDifferingFrames) >= kReportDiffering;
      if (differ)
      {
        Log("frame %u: the partner's state of frame %u differs", frame, differ_frame);
      }
      if ((differ || game_differs || late) && !scheduled && frame >= g_next_allowed)
      {
        scheduled = frame + kLead;
        g_next_allowed = scheduled + kMinGap;
        {
          std::lock_guard lock(g_mutex);
          g_scheduled = scheduled;
        }
        Log("frame %u: correction on frame %u (%s%s%s)", frame, scheduled, differ ? "state differs " : "",
            game_differs ? "checksums differ " : "", late ? "partner was late" : "");
        for (int i = 0; i < 3; ++i) // UDP: a repeat changes nothing
        {
          ao2::invite::SendResync("RSS", scheduled, "", "");
        }
      }
    }
    else
    {
      std::lock_guard lock(g_mutex);
      scheduled = g_scheduled;
    }
    if (!scheduled || frame < scheduled)
    {
      return;
    }
    {
      std::lock_guard lock(g_mutex);
      g_scheduled = 0;
    }
    if (scheduled + kMinGap < frame)
    {
      return; // of another game
    }
    if (host)
    {
      SendState(ctx, base, o, frame);
    }
    else if (frame > scheduled)
    {
      Log("frame %u: the correction of frame %u came late", frame, scheduled);
      ao2::invite::SendResync("RSN", frame, "", "");
    }
    else
    {
      ReceiveState(ctx, base, o, frame);
    }
  }
} // namespace ao2::coop
