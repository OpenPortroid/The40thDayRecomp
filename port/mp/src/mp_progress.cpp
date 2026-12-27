#include "ea_server.h"
#include "guest_call.h"
#include "mp_mouse.h"
#include "ue3_reflect.h"
#include <rex/logging.h>
#include <chrono>
#include <cmath>

using ao2::guest::LoadU32;
using ao2::guest::StoreU32;

// TU3's NetDll_connect wrapper takes a pointer to a big-endian sockaddr.
// Route only FESL. Theater, game traffic and the original address stay intact.
extern "C" REX_FUNC(__imp__mp_sub_826BC098);
extern "C" REX_FUNC(mp_sub_826BC098) {
  const auto addr = ctx.r4.u32;
  if (ctx.r5.u32 == 16 && ao2::ue3::IsReadableRange(base, addr, 16) &&
      LoadU32(base, addr) == ((2u << 16) | 18131u)) {
    uint32_t local = 0;
    if (auto port = ao2::ea::GuestLobbyPort(LoadU32(base, addr + 4), local)) {
      auto saved = ctx.r1.u64;
      auto stack = ao2::guest::ScratchStack(ctx);
      ctx.r1.u64 = stack;
      auto copy = stack + 256;
      std::memcpy(base + copy, base + addr, 16);
      StoreU32(base, copy, (2u << 16) | port);
      StoreU32(base, copy + 4, local);
      ctx.r4.u64 = copy;
      __imp__mp_sub_826BC098(ctx, base);
      ctx.r1.u64 = saved;
      return;
    }
  }
  __imp__mp_sub_826BC098(ctx, base);
}

// TU3 sub_82E1E208 registers 163 descriptors (operation, period, key, value).
// Observe before the title's online write gate. r4 is the 64-bit owner,
// r5 the descriptor index and r7 selects accumulation vs assignment.
extern "C" REX_FUNC(__imp__mp_sub_82E25690);
extern "C" REX_FUNC(mp_sub_82E25690) {
  auto manager = ctx.r3.u32, index = ctx.r5.u32;
  if (index < 163 && manager && manager == LoadU32(base, 0x83A90CDC) && index < LoadU32(base, manager + 4)) {
    auto entry = LoadU32(base, manager) + index * 16;
    auto key = LoadU32(base, entry + 8);
    if (key >= 0x82200000 && key < 0x82210000 && std::memchr(base + key, 0, 96))
      ao2::ea::GuestCounter(ctx.r4.u64, reinterpret_cast<const char *>(base + key), ctx.f1.f64,
                            ctx.r7.u8 != 0, LoadU32(base, entry) == 1);
  }
  __imp__mp_sub_82E25690(ctx, base);
}

namespace {
using namespace ao2::ue3;

uint32_t Field(const uint8_t *base, uint32_t object, const char *cls, const char *name) {
  auto off = PropertyOffset(base, cls, name, true);
  return off > 0 && IsReadableRange(base, object + off, 4) ? LoadU32(base, object + off) : 0;
}

// TU3 EWeaponNumber -> stat names (sub_82E17AB8). WeaponType instead
// describes a whole category, and cannot distinguish individual weapons.
std::string WeaponKey(const uint8_t *base, uint32_t weapon) {
  if (!weapon || !IsLive(base, weapon)) return {};
  static const std::pair<const char *, const char *> names[] = {
    {"AK47","AK_47"}, {"AT4","AT4"}, {"AtchissonAA12","AA_12"}, {"DesertEagle","DE_D"},
    {"Dragunov_SVDK","SVD"}, {"FNSCARL","SCAR_L"}, {"Glock18","G18C"}, {"HK416","M_416"},
    {"HKG36K","G36"}, {"HKMP5","MP5"}, {"MGL","MGL"}, {"QBU88","M107"}, {"QBZ03","Felin_2C"},
    {"Remington870","R870"}, {"TDIVector","TD_V"}, {"Type77","Type77"}
  };
  auto cls = ObjectName(base, LoadU32(base, weapon + 52));
  if (!cls.starts_with("AO3MPWeapon_")) return {};
  auto suffix = std::string_view(cls).substr(sizeof("AO3MPWeapon_") - 1);
  for (auto [name, key] : names)
    if (suffix == name) return std::string("mp_Weapon_") + key;
  return {};
}

// Use game time. Loading, pausing and breaks between sessions must not
// contribute wall-clock time to the player's career.
void SampleTime(const uint8_t *base, uint32_t pawn, uint32_t pri) {
  auto world = Field(base, pawn, "Actor", "WorldInfo");
  if (!world || !IsLive(base, world)) return;
  auto time = std::bit_cast<float>(Field(base, world, "WorldInfo", "TimeSeconds"));
  if (!std::isfinite(time) || time <= 0) return;
  static uint32_t lastPri, lastWeapon;
  static float previous;
  auto weapon = Field(base, pawn, "Pawn", "Weapon");
  auto dt = time - previous;
  if (pri == lastPri && dt > 0 && dt < 1) {
    ao2::ea::GuestCounter(0, "mp_Total_Time_Played", dt, true, false, true);
    if (weapon && weapon == lastWeapon) {
      auto key = WeaponKey(base, weapon);
      if (!key.empty()) ao2::ea::GuestCounter(0, (key + "_timeUsed").c_str(), dt, true, false, true);
    }
  }
  previous = time;
  lastPri = pri;
  lastWeapon = weapon;
}
} // namespace

// Observe the local weapon's actual ammunition consumption. Reloads and
// switching weapons also change CurrentAmmo, so do not diff it across frames.
extern "C" REX_FUNC(__imp__mp_sub_824BB518);
extern "C" REX_FUNC(mp_sub_824BB518) {
  auto weapon = ctx.r3.u32;
  auto controller = mp_mouse::LocalController();
  if (!controller || !IsLive(base, controller) || !IsReadableRange(base, controller + 1552, 4))
    return __imp__mp_sub_824BB518(ctx, base);
  auto pawn = LoadU32(base, controller + 1552);
  if (!pawn || !IsLive(base, pawn) || base[pawn + 0x5a] != 2 ||
      Field(base, pawn, "Pawn", "Weapon") != weapon || !IsLive(base, weapon))
    return __imp__mp_sub_824BB518(ctx, base);
  auto off = PropertyOffset(base, "AO3MPWeapon", "CurrentAmmo", true);
  if (off <= 0 || !IsReadableRange(base, weapon + off, 1)) return __imp__mp_sub_824BB518(ctx, base);
  int before = base[weapon + off];
  __imp__mp_sub_824BB518(ctx, base);
  if (!IsLive(base, weapon) || !IsReadableRange(base, weapon + off, 1) || before - base[weapon + off] != 1) return;
  auto key = WeaponKey(base, weapon);
  if (key.empty() || key == "mp_Weapon_AT4" || key == "mp_Weapon_MGL") return;
  ao2::ea::GuestCounter(0, (key + "_shotsFired").c_str(), 1, true, false, true);
  ao2::ea::GuestCounter(0, "mp_Overall_Shots_Fired", 1, true, false, true);
}

void SampleGuestProgress(const uint8_t *base) {
  using namespace ao2::ue3;
  using Clock = std::chrono::steady_clock;
  static Clock::time_point next;
  auto now = Clock::now();
  if (now < next) return;
  next = now + std::chrono::milliseconds(200);
  auto controller = mp_mouse::LocalController();
  if (!controller || !IsLive(base, controller) || !IsReadableRange(base, controller + 1552, 4)) return;
  auto pawn = LoadU32(base, controller + 1552);
  if (!pawn || !IsLive(base, pawn) || !IsReadableRange(base, pawn + 0x5a, 1)) return;
  // A local autonomous proxy is a guest. Hosts already submit UpdateStats.
  static bool guest;
  if (base[pawn + 0x5a] != 2) {
    if (guest && base[pawn + 0x5a] == 3) {
      guest = false;
      ao2::ea::FlushGuestProgress();
    }
    return;
  }
  guest = true;
  auto offset = PropertyOffset(base, "Pawn", "PlayerReplicationInfo", true);
  if (offset <= 0 || !IsReadableRange(base, pawn + offset, 4)) return;
  auto pri = LoadU32(base, pawn + offset);
  if (!pri || !IsLive(base, pri)) return;
  auto cls = LoadU32(base, pri + 52);
  if (!cls || !IsLive(base, cls)) return;
  ao2::ea::GuestMatch(controller, pri);
  SampleTime(base, pawn, pri);
  auto rank = Field(base, pri, "AO3MPPlayerReplicationInfo", "PlayerRank");
  if (rank > 0 && rank < 256)
    ao2::ea::GuestCounter(0, "CurrentRanking", rank, false, true, true);
  // Scoreboard totals cover events only scored by the authority. Never
  // count the same value again every frame or after a pawn respawn.
  static uint32_t cachedClass;
  static std::vector<Property> counters;
  if (cachedClass != cls) {
    counters.clear();
    for (auto &p : Properties(base, cls)) {
      if (p.type != "IntProperty" && p.type != "FloatProperty") continue;
      if (p.name == "Score") p.name = "mp_Points_Total";
      else if (p.name == "Deaths") p.name = "mp_Total_Deaths";
      else if (p.name == "Kills") p.name = "mp_Total_Kills";
      else continue;
      counters.push_back(p);
    }
    cachedClass = cls;
    REXLOG_INFO("MP guest: {} replicated counters on {}", counters.size(), ObjectName(base, cls));
  }
  for (auto &p : counters) {
    if (p.offset <= 0 || !IsReadableRange(base, pri + p.offset, 4)) continue;
    auto bits = LoadU32(base, pri + p.offset);
    double value = p.type == "FloatProperty" ? double(std::bit_cast<float>(bits)) : double(int32_t(bits));
    if (std::isfinite(value) && std::abs(value) < 1000000)
      ao2::ea::GuestCounter(0, p.name.c_str(), value, false, false, true);
  }
}
