// recoil.cpp - Weapon and hit recoil at the console's rate.
//
// A shot adds a turn velocity to the player controller
// (AO2PlayerController::ApplyWeaponRecoil, sub_82454A80: controller+3184,
// float pitch / yaw / roll in rotation units per second); a hit adds one at
// +3208 (ComputeAndApplyHitRecoil). UpdateLookingAction (sub_82467AC0, f1 =
// dt) turns the look rotation by velocity x dt and only then brakes the
// velocity by a deceleration x dt: 50000 units/s^2 for the weapon, [+3076]
// for hits (both to zero at a speed of 0.1 or less). The game was made for 30
// FPS, where a shot's velocity (140-750) is gone after one step: the kick is
// v / 30. At 60 steps a second it is v / 60, at 120 v / 120 - the recoil all
// but disappeared above 30 FPS, while the camera shake of the shots (camera
// modifiers, made frame rate independent) stayed as strong.
//
// Here the velocities run on a 30 Hz clock of their own: before the call the
// field gets the turn that clock gives over this step's dt (as a velocity:
// turn / dt, which the game multiplies by dt again), after it the velocity
// left, braked once per 1/30 s. A new impulse starts a 30 Hz step. The turn
// of each step of the console is spread over the real steps it spans, so
// the kick is the console's and still smooth.
//
// Online co-op: the look rotation is lockstep state. The emulation depends
// only on the guest state and dt, the same on both machines, and is always
// on there (ao2_recoil_hz applies to single player).
#include "recoil.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <unordered_map>

#include <rex/cvar.h>

#include "coop.h"
#include "guest_call.h"

REXCVAR_DEFINE_INT32(ao2_recoil_hz, 30, "Gameplay",
                     "Weapon and hit recoil as at this frame rate (the console's: 30); 0 = as the game computes it "
                     "(weaker at higher simulation rates). Online co-op always uses 30")
    .range(0, 240);

namespace
{
  constexpr uint32_t kWeaponVelocity = 3184;
  constexpr uint32_t kHitVelocity = 3208;
  constexpr uint32_t kHitDeceleration = 3076;
  constexpr float kWeaponDeceleration = 50000.0f; // [0x82022DDC]
  constexpr float kStopSpeed = 0.1f;              // [0x820014F4]
  constexpr int kOnlineHz = 30;

  struct Channel
  {
    float v[3] = {}; // velocity left, as written back
    float left = 0;  // of the current 30 Hz step
    float next[3] = {};
    bool pending = false;
  };

  struct State
  {
    Channel weapon, hit;
  };

  std::unordered_map<uint32_t, State> g_states;

  float LoadF32(const uint8_t *base, uint32_t addr)
  {
    return std::bit_cast<float>(ao2::guest::LoadU32(base, addr));
  }
  void StoreF32(uint8_t *base, uint32_t addr, float f)
  {
    ao2::guest::StoreU32(base, addr, std::bit_cast<uint32_t>(f));
  }

  float Length(const float v[3])
  {
    return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  }

  // One brake of the game's, over a step of `period`.
  void Brake(float v[3], float deceleration, float period)
  {
    float speed = Length(v);
    if (!(speed > kStopSpeed))
    {
      v[0] = v[1] = v[2] = 0.0f;
      return;
    }
    float k = 1.0f - std::min(deceleration * period, speed) / speed;
    for (int i = 0; i < 3; ++i)
    {
      v[i] *= k;
    }
  }

  void Before(uint8_t *base, uint32_t addr, Channel &c, float deceleration, float dt, float period)
  {
    c.pending = false;
    float v[3];
    for (int i = 0; i < 3; ++i)
    {
      v[i] = LoadF32(base, addr + i * 4);
    }
    if (v[0] == 0.0f && v[1] == 0.0f && v[2] == 0.0f)
    {
      c = Channel{};
      return;
    }
    if (v[0] != c.v[0] || v[1] != c.v[1] || v[2] != c.v[2] || !(c.left > 0.0f))
    {
      c.left = period; // a new impulse
    }
    float turn[3] = {};
    float rest = dt;
    for (int n = 0; rest > 0.0f && n < 64 && (v[0] != 0.0f || v[1] != 0.0f || v[2] != 0.0f); ++n)
    {
      float s = std::min(rest, c.left);
      for (int i = 0; i < 3; ++i)
      {
        turn[i] += v[i] * s;
      }
      rest -= s;
      c.left -= s;
      if (c.left <= period * 1e-4f)
      {
        Brake(v, deceleration, period);
        c.left = period;
      }
    }
    for (int i = 0; i < 3; ++i)
    {
      StoreF32(base, addr + i * 4, turn[i] / dt);
      c.next[i] = v[i];
    }
    c.pending = true;
  }

  void After(uint8_t *base, uint32_t addr, Channel &c)
  {
    if (!c.pending)
    {
      return;
    }
    for (int i = 0; i < 3; ++i)
    {
      StoreF32(base, addr + i * 4, c.next[i]);
      c.v[i] = c.next[i];
    }
    c.pending = false;
  }
} // namespace

namespace ao2::recoil
{
  void BeforeLook(uint8_t *base, uint32_t controller, double dt)
  {
    int hz = ao2::coop::InNetworkGame(base) ? kOnlineHz : REXCVAR_GET(ao2_recoil_hz);
    if (!controller || hz <= 0 || !(dt > 0.0) || dt > 0.5)
    {
      if (controller)
      {
        g_states.erase(controller);
      }
      return;
    }
    State &s = g_states[controller];
    float period = 1.0f / float(hz);
    Before(base, controller + kWeaponVelocity, s.weapon, kWeaponDeceleration, float(dt), period);
    Before(base, controller + kHitVelocity, s.hit, LoadF32(base, controller + kHitDeceleration), float(dt), period);
  }

  void AfterLook(uint8_t *base, uint32_t controller)
  {
    auto it = g_states.find(controller);
    if (it == g_states.end())
    {
      return;
    }
    After(base, controller + kWeaponVelocity, it->second.weapon);
    After(base, controller + kHitVelocity, it->second.hit);
  }
} // namespace ao2::recoil
