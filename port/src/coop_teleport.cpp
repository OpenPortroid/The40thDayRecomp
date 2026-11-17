// coop_teleport.cpp - Debug: the co-op partner's character to this player's.
//
// Online co-op is a lockstep simulation (coop.h): a move made on one machine
// only desyncs the game. So a teleport is a scheduled event of both
// machines, as the cutscene skip is passed on, but exact: the player who asks
// picks a lockstep frame kLead frames ahead and the two characters by their
// object names (the same on both machines, e.g. AO2Char_ma_salemMedium_0),
// does it itself on that frame and sends TELEPORT (coop_invite.cpp) so the
// partner does it on the same frame. Right before that frame's UWorld::Tick
// (coop_checksum.cpp's hook) both read the asking player's character's place
// - the same simulated state - and move the partner's next to it with
// UWorld::FarMoveActor (sub_829F8AF0, what Actor.SetLocation calls:
// r3 = GWorld, r4 = actor, r5 = &location, r6 = test, r7 = no check,
// r8 = attached move): the first free spot of four kDistance away, else onto
// it unchecked. A packet that comes when its frame has gone by already is
// left alone (teleport.log says so; the game will desync then).
#include "coop.h"
#include "coop_invite.h"
#include "guest_call.h"
#include "log_files.h"
#include "ue3_reflect.h"

#include <atomic>
#include <bit>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace
{
  constexpr uint32_t kWorld = 0x837BCE50;       // GWorld
  constexpr uint32_t kFarMoveActor = 0x829F8AF0;
  constexpr uint32_t kPawnOffset = 528;         // Controller.Pawn
  constexpr uint32_t kLead = 45;                // lockstep frames from the request to the move
  constexpr float kDistance = 120.0f;           // from the asking player's character

  using ao2::guest::LoadU32;
  using ao2::guest::StoreU32;

  struct Teleport
  {
    uint32_t frame = 0;
    std::string to, move; // character names: the asking player's, the one moved
  };

  std::atomic<bool> g_request{false};
  std::mutex g_mutex;
  std::vector<Teleport> g_pending; // g_mutex
  std::string g_status;            // g_mutex

  void Log(const char *fmt, ...)
  {
    static FILE *f = ao2::OpenLogFile("teleport.log");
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

  int32_t LocationOffset(const uint8_t *base)
  {
    static int32_t offset = -2;
    if (offset == -2)
    {
      offset = ao2::ue3::PropertyOffset(base, "Actor", "Location");
    }
    return offset;
  }

  // The characters of the level's player controllers (the local one first),
  // with their names.
  std::vector<std::pair<uint32_t, std::string>> PlayerPawns(const uint8_t *base)
  {
    std::vector<std::pair<uint32_t, std::string>> out;
    uint32_t local = ao2::guest::LocalController(base);
    uint32_t cls = ao2::ue3::FindClass(base, "PlayerController");
    if (!ao2::ue3::IsLive(base, local) || !cls)
    {
      return out;
    }
    uint32_t level = LoadU32(base, local + 40);
    auto add = [&](uint32_t controller) {
      uint32_t pawn = LoadU32(base, controller + kPawnOffset);
      if (ao2::ue3::IsLive(base, pawn))
      {
        out.emplace_back(pawn, ao2::ue3::ObjectName(base, pawn));
      }
    };
    add(local);
    if (out.empty())
    {
      return out;
    }
    for (uint32_t i = 0, n = ao2::ue3::ObjectCount(base); i < n; ++i)
    {
      uint32_t object = ao2::ue3::ObjectAt(base, i);
      if (object && object != local && LoadU32(base, object + 40) == level && ao2::ue3::IsA(base, object, cls))
      {
        add(object);
      }
    }
    return out;
  }

  void Apply(PPCContext &ctx, uint8_t *base, const Teleport &t)
  {
    int32_t location = LocationOffset(base);
    uint32_t to = 0, move = 0;
    for (const auto &[pawn, name] : PlayerPawns(base))
    {
      to = name == t.to ? pawn : to;
      move = name == t.move ? pawn : move;
    }
    uint32_t world = LoadU32(base, kWorld);
    if (!to || !move || to == move || location < 0 || !world)
    {
      Log("frame %u: %s / %s not found, nothing moved", t.frame, t.to.c_str(), t.move.c_str());
      return;
    }
    float x = std::bit_cast<float>(LoadU32(base, to + uint32_t(location)));
    float y = std::bit_cast<float>(LoadU32(base, to + uint32_t(location) + 4));
    float z = std::bit_cast<float>(LoadU32(base, to + uint32_t(location) + 8));
    const float spots[5][2] = {{kDistance, 0}, {-kDistance, 0}, {0, kDistance}, {0, -kDistance}, {0, 0}};
    uint32_t stack = ao2::guest::ScratchStack(ctx);
    uint32_t dest = stack + 256;
    for (int i = 0; i < 5; ++i)
    {
      StoreU32(base, dest, std::bit_cast<uint32_t>(x + spots[i][0]));
      StoreU32(base, dest + 4, std::bit_cast<uint32_t>(y + spots[i][1]));
      StoreU32(base, dest + 8, std::bit_cast<uint32_t>(z));
      PPCContext keep = ctx;
      ctx.r7.u64 = i == 4; // the last try: no check
      ctx.r8.u64 = 0;
      uint32_t ok = ao2::guest::Call(ctx, base, kFarMoveActor, stack, world, move, dest, 0, i == 4);
      ctx = keep;
      if (ok)
      {
        Log("frame %u: %s moved to %s (spot %d: %.0f %.0f %.0f)", t.frame, t.move.c_str(), t.to.c_str(), i,
            x + spots[i][0], y + spots[i][1], z);
        return;
      }
    }
    Log("frame %u: %s could not be moved to %s", t.frame, t.move.c_str(), t.to.c_str());
  }
} // namespace

namespace ao2::coop
{
  void RequestTeleport()
  {
    g_request = true;
  }

  void RemoteTeleport(uint32_t frame, const std::string &to, const std::string &move)
  {
    std::lock_guard lock(g_mutex);
    for (const Teleport &t : g_pending)
    {
      if (t.frame == frame && t.move == move)
      {
        return; // a resend
      }
    }
    g_pending.push_back({frame, to, move});
  }

  std::string TeleportStatus()
  {
    std::lock_guard lock(g_mutex);
    return g_status;
  }

  void TeleportBeforeWorldTick(PPCContext &ctx, uint8_t *base)
  {
    bool network = InNetworkGame(base);
    uint32_t frame = SyncFrame(base);
    if (g_request.exchange(false))
    {
      auto pawns = network ? PlayerPawns(base) : decltype(PlayerPawns(base)){};
      if (pawns.size() != 2)
      {
        Log("frame %u: no teleport - %zu player characters (online co-op only)", frame, pawns.size());
      }
      else
      {
        Teleport t{frame + kLead, pawns[0].second, pawns[1].second};
        Log("frame %u: asked for %s to %s on frame %u", frame, t.move.c_str(), t.to.c_str(), t.frame);
        RemoteTeleport(t.frame, t.to, t.move);
        for (int i = 0; i < 3; ++i) // UDP: the partner drops resends
        {
          ao2::invite::SendTeleport(t.frame, t.to, t.move);
        }
      }
    }
    std::vector<Teleport> due;
    {
      std::lock_guard lock(g_mutex);
      if (g_pending.empty())
      {
        return;
      }
      std::erase_if(g_pending, [&](const Teleport &t) {
        bool apart = t.frame > frame + 600 || frame > t.frame + 600; // another game, or a level ago
        if (apart || t.frame == frame || !network)
        {
          if (!apart && network)
          {
            due.push_back(t);
          }
          return true;
        }
        if (t.frame < frame)
        {
          due.push_back({0, t.to, t.move}); // frame 0 = late
          return true;
        }
        return false;
      });
    }
    for (const Teleport &t : due)
    {
      if (t.frame)
      {
        Apply(ctx, base, t);
      }
      else
      {
        Log("frame %u: the partner's teleport (%s to %s) came after its frame - not done, the game desyncs", frame,
            t.move.c_str(), t.to.c_str());
      }
    }
  }
} // namespace ao2::coop
