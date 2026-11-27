// coop_checksum.cpp - What goes into the lockstep's checksum 1, frame by frame.
//
// The frame sync object (coop.h) carries two 16-bit checksum words: +48 = the
// shared rand() the sync tick draws at its start (XORed in), +50 = what
// UWorld::Tick (sub_82A01888, from UGameEngine::Tick) adds at its end: for
// every actor of the level (FActorIterator sub_82A09DC8) it calls
// sub_82895FA0, then checks its class with sub_823F8A50 (called from
// 0x82A023E0) and XORs that controller's words +240..+260 (Actor.Location and
// Actor.Rotation) into +50. Not while the world is paused (sub_829E8F28).
// The next sync tick builds the record of the next frame with it
// (sub_82C97D60) and clears +48 / +50 at its end; sub_82C9AC78 compares the
// records ("checksum 1" in coop_debug.log's DESYNC lines).
//
// --ao2_coop_checksum_log=true writes checksum.log in a network game, one line
// per world tick (game thread):
//   F <frame> cs1 <+50 before>><+50 after> xor <computed> <ok|BAD>
//     | <controller> loc <x y z> rot <p y r> pawn <name> loc <x y z> rot <p y r> st <key=value...> ...
// frame = the sync object's +96 during the world tick (the record that
// carries it is frame + 1); the words as raw hex (exact comparison); ok =
// the logged controllers account for the whole change of +50. The pawn's
// place is not in the checksum (context). A world tick without the hash
// (paused) logs no controllers. The lobby logs too; its frames restart at
// the level start. tools/checksum_diff.py compares the logs of both machines.
// A line
//   BETWEEN <frame> <controller> | was <state> | now <state>
// before a world tick says its pawn's place or its camera (c_* below) changed
// since the last world tick ended - outside the simulation (the drawing, a
// port hook, the debug teleport).
//
// Checksum 0 is a number of the game thread's rand() (sub_82D807A8). Its
// state is the thread's own (TLS block [r13] + 4; the shared one at
// 0x83725790 is used only while [0x837619E8] is set, and it is 0 here). With
// --ao2_coop_rand_log=true rand.log has every number the game thread takes
// in a network game:
//   R <frame> <t|s> <state before>><state after> <return addresses...>
// t = inside UWorld::Tick, s = outside (the sync tick and the rest of the
// engine tick); the return addresses are the guest stack's back chain.
// tools/rand_diff.py finds the first call that differs between the machines.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <rex/cvar.h>
#include <rex/ppc.h>

#include "aspect_ratio.h"
#include "coop.h"
#include "log_files.h"
#include "ue3_reflect.h"

REXCVAR_DEFINE_BOOL(ao2_coop_checksum_log, false, "Debug",
                    "Log the parts of the lockstep checksum 1 (PlayerControllers' Location / Rotation) of every "
                    "world tick to checksum.log (compare two machines with tools/checksum_diff.py)");
REXCVAR_DEFINE_BOOL(ao2_coop_rand_log, false, "Debug",
                    "Log every number taken from the shared rand() state (lockstep checksum 0) with its callers to "
                    "rand.log (compare two machines with tools/rand_diff.py)");

namespace
{
  constexpr uint32_t kFrameSync = 0x837BD7CC;
  constexpr uint32_t kHashClassCheckReturn = 0x82A023E4;
  constexpr uint32_t kHashOffset = 240;            // Actor.Location (3 words), then Actor.Rotation (3)

  using ao2::coop::Load32;

  uint32_t Load16(const uint8_t *base, uint32_t addr)
  {
    return uint32_t(base[addr]) << 8 | base[addr + 1];
  }

  bool Plausible(uint32_t p)
  {
    return p >= 0x40000000 && p < 0x90000000 && !(p & 3);
  }

  FILE *Log()
  {
    static FILE *f = ao2::OpenLogFile("checksum.log");
    return f;
  }

  FILE *RandLog()
  {
    static FILE *f = ao2::OpenLogFile("rand.log");
    return f;
  }

  bool g_in_tick = false;          // inside a logged UWorld::Tick (game thread)
  bool g_in_world_tick = false;    // inside any UWorld::Tick (rand.log)
  std::atomic<std::thread::id> g_game_thread; // the one that runs UWorld::Tick (rand.log)
  std::vector<uint32_t> g_actors;  // the controllers its hash took, in order

  void AppendWords(const uint8_t *base, uint32_t actor, uint32_t offset, std::string &out)
  {
    char buf[96];
    std::snprintf(buf, sizeof(buf), " loc %08X %08X %08X rot %08X %08X %08X", Load32(base, actor + offset),
                  Load32(base, actor + offset + 4), Load32(base, actor + offset + 8),
                  Load32(base, actor + offset + 12), Load32(base, actor + offset + 16),
                  Load32(base, actor + offset + 20));
    out += buf;
  }

  // What turns and moves a pawn, after the world tick: " st key=hex[,hex...]".
  // Simulated: ts WorldInfo.TimeSeconds, dr DesiredRotation, rr RotationRate,
  // ph Physics, vel Velocity, acc Acceleration, rm the mesh's RootMotionMode /
  // RootMotionRotationMode, rmd its RootMotionDelta (8 words). r_* are
  // written by the renderer (may differ between the machines; the simulation
  // must not depend on them): r_alrt Actor.LastRenderTime, r_mlrt the mesh's
  // LastRenderTime, r_lod its PredictedLODLevel, r_f80 its word with
  // bAO2SkipTick, r_f896 the one with bUpdateSkelWhenNotRendered.
  void AppendPawnState(const uint8_t *base, uint32_t pawn, std::string &out)
  {
    struct Field
    {
      const char *key, *cls, *prop;
      uint32_t words; // 0 = a byte
      bool mesh;
      int32_t offset;
    };
    static Field fields[] = {
        {"dr", "Actor", "DesiredRotation", 3, false, -2},
        {"rr", "Actor", "RotationRate", 3, false, -2},
        {"ph", "Actor", "Physics", 0, false, -2},
        {"vel", "Actor", "Velocity", 3, false, -2},
        {"acc", "Actor", "Acceleration", 3, false, -2},
        {"rm", "SkeletalMeshComponent", "RootMotionMode", 0, true, -2},
        {"rmr", "SkeletalMeshComponent", "RootMotionRotationMode", 0, true, -2},
        {"rmd", "SkeletalMeshComponent", "RootMotionDelta", 8, true, -2},
        {"r_alrt", "Actor", "LastRenderTime", 1, false, -2},
        {"r_mlrt", "PrimitiveComponent", "LastRenderTime", 1, true, -2},
        {"r_lod", "SkeletalMeshComponent", "PredictedLODLevel", 1, true, -2},
        {"r_f80", "ActorComponent", "TickGroup", 1, true, -2},
        {"r_f896", "SkeletalMeshComponent", "bForceDiscardRootMotion", 1, true, -2},
    };
    static int32_t mesh_offset = -2, world_info = -2, time_seconds = -2;
    if (mesh_offset == -2)
    {
      mesh_offset = ao2::ue3::PropertyOffset(base, "Pawn", "Mesh");
      world_info = ao2::ue3::PropertyOffset(base, "Actor", "WorldInfo");
      time_seconds = ao2::ue3::PropertyOffset(base, "WorldInfo", "TimeSeconds");
      for (Field &f : fields)
      {
        f.offset = ao2::ue3::PropertyOffset(base, f.cls, f.prop);
      }
      // The flag words: TickGroup is the byte after the word with bAO2SkipTick
      // (+80, +84), bForceDiscardRootMotion is in the word itself (+896).
      fields[11].offset = fields[11].offset >= 4 ? fields[11].offset - 4 : -1;
    }
    char buf[128];
    out += " st";
    uint32_t info = world_info >= 0 ? Load32(base, pawn + uint32_t(world_info)) : 0;
    if (Plausible(info) && time_seconds >= 0)
    {
      std::snprintf(buf, sizeof(buf), " ts=%08X", Load32(base, info + uint32_t(time_seconds)));
      out += buf;
    }
    uint32_t mesh = mesh_offset >= 0 ? Load32(base, pawn + uint32_t(mesh_offset)) : 0;
    for (const Field &f : fields)
    {
      uint32_t object = f.mesh ? mesh : pawn;
      if (f.offset < 0 || !Plausible(object))
      {
        continue;
      }
      uint32_t at = object + uint32_t(f.offset);
      int n = std::snprintf(buf, sizeof(buf), " %s=", f.key);
      if (f.words == 0)
      {
        n += std::snprintf(buf + n, sizeof(buf) - n, "%02X", base[at]);
      }
      for (uint32_t i = 0; i < f.words; ++i)
      {
        n += std::snprintf(buf + n, sizeof(buf) - n, i ? ",%08X" : "%08X", Load32(base, at + i * 4));
      }
      out += buf;
    }
  }

  // The controller's camera, after the world tick (the shots aim along it),
  // appended to its pawn's " st": c_cc PlayerCamera.CameraCache (TimeStamp,
  // POV location, rotation, FOV), c_vt its ViewTarget.Target, c_vp
  // ViewTarget.POV; of the view target when it is a CameraActor (the
  // player's AO2CameraActor): c_loc / c_rot its Location / Rotation, c_fov
  // FOVAngle, c_aspect AspectRatio, c_ml / c_mr CameraModifiers_Location / _Rotation, c_prd
  // PreciseRotationDelta, c_scl StableCameraLocation, c_ref
  // ReferenceLocation, c_ut UpdateTime, c_fvl FocusViewportLocation.
  // c_look is the character's look input, c_wr and c_hr the controller's
  // weapon and hit recoil velocities feeding the next look update.
  void AppendCameraState(const uint8_t *base, uint32_t controller, std::string &out)
  {
    struct Field
    {
      const char *key, *cls, *prop;
      uint32_t words, skip; // skip: words into the property
      int32_t offset;
    };
    static Field camera[] = {
        {"c_cc", "Camera", "CameraCache", 8, 0, -2},
        {"c_vp", "Camera", "ViewTarget", 7, 2, -2},
    };
    static Field actor[] = {
        {"c_loc", "Actor", "Location", 3, 0, -2},
        {"c_rot", "Actor", "Rotation", 3, 0, -2},
        {"c_fov", "CameraActor", "FOVAngle", 1, 0, -2},
        {"c_aspect", "CameraActor", "AspectRatio", 1, 0, -2},
        {"c_ml", "CameraActor", "CameraModifiers_Location", 3, 0, -2},
        {"c_mr", "CameraActor", "CameraModifiers_Rotation", 3, 0, -2},
        {"c_prd", "CameraActor", "PreciseRotationDelta", 3, 0, -2},
        {"c_scl", "CameraActor", "StableCameraLocation", 3, 0, -2},
        {"c_ref", "TCCameraActor", "ReferenceLocation", 3, 0, -2},
        {"c_ut", "TCCameraActor", "UpdateTime", 1, 0, -2},
        {"c_fvl", "TCCameraActor", "FocusViewportLocation", 3, 0, -2},
    };
    static Field look{"c_look", "AO2Character", "AbsoluteLookingRotation", 3, 0, -2};
    constexpr Field weapon_recoil{"c_wr", nullptr, nullptr, 3, 0, 3184};
    constexpr Field hit_recoil{"c_hr", nullptr, nullptr, 3, 0, 3208};
    static int32_t player_camera = -2, view_target = -2;
    static uint32_t camera_actor_class = 0;
    if (player_camera == -2)
    {
      player_camera = ao2::ue3::PropertyOffset(base, "PlayerController", "PlayerCamera");
      view_target = ao2::ue3::PropertyOffset(base, "Camera", "ViewTarget");
      camera_actor_class = ao2::ue3::FindClass(base, "CameraActor");
      look.offset = ao2::ue3::PropertyOffset(base, look.cls, look.prop);
      for (Field &f : camera)
      {
        f.offset = ao2::ue3::PropertyOffset(base, f.cls, f.prop);
      }
      for (Field &f : actor)
      {
        f.offset = ao2::ue3::PropertyOffset(base, f.cls, f.prop);
      }
    }
    auto append = [&](uint32_t object, const Field &f) {
      if (f.offset < 0)
      {
        return;
      }
      char buf[128];
      uint32_t at = object + uint32_t(f.offset) + f.skip * 4;
      int n = std::snprintf(buf, sizeof(buf), " %s=", f.key);
      for (uint32_t i = 0; i < f.words; ++i)
      {
        n += std::snprintf(buf + n, sizeof(buf) - n, i ? ",%08X" : "%08X", Load32(base, at + i * 4));
      }
      out += buf;
    };
    // TU3's recoil fields are also used by recoil.cpp.
    append(controller, weapon_recoil);
    append(controller, hit_recoil);
    constexpr uint32_t kCharacter = 2444; // AO2PlayerController's character, also used by mouse_aim.cpp
    const uint32_t character = Load32(base, controller + kCharacter);
    if (Plausible(character) && ao2::ue3::IsLive(base, character))
    {
      append(character, look);
    }
    uint32_t cam = player_camera >= 0 ? Load32(base, controller + uint32_t(player_camera)) : 0;
    if (!Plausible(cam) || !ao2::ue3::IsLive(base, cam))
    {
      return;
    }
    for (const Field &f : camera)
    {
      append(cam, f);
    }
    uint32_t target = view_target >= 0 ? Load32(base, cam + uint32_t(view_target)) : 0;
    if (!Plausible(target) || !ao2::ue3::IsLive(base, target))
    {
      return;
    }
    out += " c_vt=" + ao2::ue3::ObjectName(base, target);
    if (camera_actor_class && ao2::ue3::IsA(base, target, camera_actor_class))
    {
      for (const Field &f : actor)
      {
        append(target, f);
      }
    }
  }

  // Between world ticks only the sync tick (the replayed input) may change the
  // simulation. The cameras and pawns' places of the hashed controllers as
  // the last world tick left them; the next one compares (BETWEEN lines).
  std::vector<std::pair<uint32_t, std::string>> g_after_tick;

  std::string BetweenTicksState(const uint8_t *base, uint32_t controller, int32_t pawn_offset, int32_t location)
  {
    std::string s;
    uint32_t pawn = pawn_offset >= 0 ? Load32(base, controller + uint32_t(pawn_offset)) : 0;
    if (Plausible(pawn) && location >= 0)
    {
      s += "pawn";
      AppendWords(base, pawn, uint32_t(location), s);
    }
    AppendCameraState(base, controller, s);
    return s;
  }
} // namespace

// The TU3 hash loop passes the actor in r3 and tests the boolean result.
extern "C" REX_FUNC(__imp__sub_823F8A50);
extern "C" REX_FUNC(sub_823F8A50)
{
  bool hash = g_in_tick && uint32_t(ctx.lr) == kHashClassCheckReturn;
  uint32_t actor = ctx.r3.u32;
  __imp__sub_823F8A50(ctx, base);
  if (hash && ctx.r3.u32)
  {
    g_actors.push_back(actor);
  }
}

// UWorld::Tick (r3 = world, r4 = tick type, f1 = dt).
extern "C" REX_FUNC(__imp__sub_82A01888);
extern "C" REX_FUNC(sub_82A01888)
{
  g_game_thread = std::this_thread::get_id();
  uint32_t sync = Load32(base, kFrameSync);
  bool logging = REXCVAR_GET(ao2_coop_checksum_log) && sync && ao2::coop::InNetworkGame(base) && Log();

  static int32_t pawn_offset = -2, location = -1, rotation = -1;
  if (logging && pawn_offset == -2)
  {
    pawn_offset = ao2::ue3::PropertyOffset(base, "Controller", "Pawn");
    location = ao2::ue3::PropertyOffset(base, "Actor", "Location");
    rotation = ao2::ue3::PropertyOffset(base, "Actor", "Rotation");
    std::fprintf(Log(), "# offsets: Actor.Location %d Rotation %d Controller.Pawn %d (hash words at %u)\n", location,
                 rotation, pawn_offset, kHashOffset);
  }
  if (logging)
  {
    // What changed the cameras or pawns' places since the last world tick
    // (the drawing, a hook): the simulation then goes on from a state the
    // partner may not have.
    for (const auto &[controller, was] : g_after_tick)
    {
      if (!ao2::ue3::IsLive(base, controller))
      {
        continue;
      }
      std::string now = BetweenTicksState(base, controller, pawn_offset, location);
      if (now != was)
      {
        std::fprintf(Log(), "BETWEEN %u %s | was %s | now %s\n", Load32(base, sync + 96),
                     ao2::ue3::ObjectName(base, controller).c_str(), was.c_str(), now.c_str());
      }
    }
  }
  g_after_tick.clear();

  ao2::coop::TeleportBeforeWorldTick(ctx, base);
  ao2::coop::ResyncBeforeWorldTick(ctx, base);
  ao2::coop::ForceRenderedBeforeWorldTick(base);
  const uint32_t before = logging ? Load16(base, sync + 50) : 0;
  g_actors.clear();
  g_in_tick = logging;
  g_in_world_tick = true;
  {
    ao2::aspect::ScopedViewport viewport(base, ao2::aspect::ViewportUse::Simulation);
    __imp__sub_82A01888(ctx, base);
  }
  g_in_tick = g_in_world_tick = false;
  ao2::coop::ForceRenderedAfterWorldTick(base);
  if (REXCVAR_GET(ao2_coop_rand_log) && RandLog())
  {
    std::fflush(RandLog());
  }
  if (!logging)
  {
    return;
  }

  uint32_t after = Load16(base, sync + 50), sum = 0;
  std::string parts;
  for (uint32_t actor : g_actors)
  {
    for (uint32_t i = 0; i < 6; ++i)
    {
      sum ^= Load32(base, actor + kHashOffset + i * 4);
    }
    parts += " " + ao2::ue3::ObjectName(base, actor);
    AppendWords(base, actor, kHashOffset, parts);
    uint32_t pawn = pawn_offset >= 0 ? Load32(base, actor + uint32_t(pawn_offset)) : 0;
    if (Plausible(pawn) && location >= 0 && rotation == location + 12)
    {
      parts += " pawn " + ao2::ue3::ObjectName(base, pawn);
      AppendWords(base, pawn, uint32_t(location), parts);
      AppendPawnState(base, pawn, parts);
      AppendCameraState(base, actor, parts);
    }
    parts += " ;";
    g_after_tick.emplace_back(actor, BetweenTicksState(base, actor, pawn_offset, location));
  }
  bool ok = ((before ^ sum) & 0xFFFF) == after;
  std::fprintf(Log(), "F %u cs1 %04X>%04X xor %04X %s |%s\n", Load32(base, sync + 96), before, after, sum & 0xFFFF,
               ok ? "ok" : "BAD", parts.c_str());
  std::fflush(Log());
}

namespace ao2::coop
{
  // rand() (sub_82D807A8) returned: `state_before` was this thread's state
  // at its call (decouple.cpp's hook). Any thread; only the game thread's
  // numbers are logged.
  void NoteRand(PPCContext &ctx, uint8_t *base, uint32_t state_before)
  {
    if (!REXCVAR_GET(ao2_coop_rand_log) || std::this_thread::get_id() != g_game_thread.load() ||
        RandIsCosmetic() || !InNetworkGame(base) || !RandLog())
    {
      return;
    }
    uint32_t tls = ctx.r13.u32 ? Load32(base, ctx.r13.u32) : 0;
    uint32_t after = tls ? Load32(base, tls + 4) : 0;
    if (after == state_before)
    {
      return;
    }
    char line[256];
    int n = std::snprintf(line, sizeof(line), "R %u %c %08X>%08X %08X", SyncFrame(base), g_in_world_tick ? 't' : 's',
                          state_before, after, uint32_t(ctx.lr));
    // The back chain up to the end of this thread's stack (the committed
    // region it is in; the outermost frame points past it).
    static thread_local uint32_t stack_end = 0;
    if (!stack_end)
    {
      MEMORY_BASIC_INFORMATION info{};
      if (VirtualQuery(base + ctx.r1.u32, &info, sizeof(info)))
      {
        stack_end = uint32_t(static_cast<const uint8_t *>(info.BaseAddress) + info.RegionSize - base);
      }
    }
    uint32_t sp = ctx.r1.u32;
    for (int i = 0; i < 12 && n < 230; ++i)
    {
      uint32_t next = Load32(base, sp);
      if (next <= sp || uint64_t(next) + 4 > stack_end)
      {
        break;
      }
      sp = next;
      n += std::snprintf(line + n, sizeof(line) - n, " %08X", Load32(base, sp - 8));
    }
    std::fprintf(RandLog(), "%s\n", line);
  }
} // namespace ao2::coop

// AO2Weapon's instant fire (sub_82501B60, r3 = weapon): it traces the shot
// into its impact list (TArray of 80-byte ImpactInfo at +1832, count +1836;
// HitActor first) and processes every impact (vtable +1324), which may take
// rand() numbers - a hit on one machine only desyncs the game. With
// ao2_coop_rand_log rand.log gets, after every shot,
//   H <frame> <weapon> n=<impacts> m=<+1848> | <impact: 20 words, objects by name> ; ...
// in the order of the R lines, so tools/rand_diff.py shows the shots too.
extern "C" REX_FUNC(__imp__sub_82501B60);
extern "C" REX_FUNC(sub_82501B60)
{
  uint32_t weapon = ctx.r3.u32;
  __imp__sub_82501B60(ctx, base);
  if (!REXCVAR_GET(ao2_coop_rand_log) || !RandLog())
  {
    return;
  }
  uint32_t list = Load32(base, weapon + 1832), count = Load32(base, weapon + 1836);
  std::string line = "H " + std::to_string(ao2::coop::SyncFrame(base)) + " " + ao2::ue3::ObjectName(base, weapon) +
                     " n=" + std::to_string(count) + " m=" + std::to_string(Load32(base, weapon + 1848)) + " |";
  for (uint32_t i = 0; i < count && i < 8 && Plausible(list); ++i)
  {
    for (uint32_t w = 0; w < 20; ++w)
    {
      uint32_t v = Load32(base, list + i * 80 + w * 4);
      char buf[16];
      std::snprintf(buf, sizeof(buf), " %08X", v);
      line += Plausible(v) && ao2::ue3::IsLive(base, v) ? " " + ao2::ue3::ObjectName(base, v) : std::string(buf);
    }
    line += " ;";
  }
  std::fprintf(RandLog(), "%s\n", line.c_str());
}
