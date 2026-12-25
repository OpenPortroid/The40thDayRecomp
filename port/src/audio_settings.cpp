#include "mp_mode.h"
// audio_settings.cpp - The sound settings of the F1 menu (Sound).
//
// The whole sound: the SDK's output stage (rex/audio/downmix.h), one master
// gain on the game's mix as it reaches the device.
// - ao2_volume: the master gain (0..1.5; above 1 the stage clamps peaks);
// - ao2_audio_mute: silence;
// - ao2_audio_background_mute: silence while the game's window has no focus.
// A thread applies them every 10 ms and ramps the gain (about 150 ms from
// silence to full), so muting and the focus change do not click.
//
// Speech, effects and music: the game's sound is Wwise (2008, bank version
// 45). Its mix is a tree of buses in Init.bnk, and every bus's volume is bound
// to a game parameter of its own (an RTPC, 0..100 -> -96.3..0 dB, linear in
// dB), which the game's mixer sets through AK::SoundEngine::SetRTPCValue
// (sub_830D7B60: r3 the parameter's id, f1 the value, r5 the game object).
// The buses, sorted by the banks that send to them:
// - music: 022F9304 (every FINAL_MUSIC_*, MUSIC_*, the stingers) and its
//   children;
// - speech: 0E38E66D (in-world dialogue, its five children), 2582C0D6 (the
//   scenes' and the intro's lines), 1DBCF49F and 03D73D88 (the menus' and
//   the radio's voices);
// - effects: the other buses under the master's three branches.
// The hook moves a bus's value by the slider's level in dB (20 log10 g /
// 0.963 per unit), and a slider's change sends the last values again from the
// game thread. Lines whose sounds go to the master bus directly (some enemy
// and partner calls) follow none of the three, only the master volume.
// settings\audio.toml keeps all of it (written by the F1 menu, read at start).

#include "audio_settings.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>

#include <windows.h>

#include <rex/audio/downmix.h>
#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ppc.h>
#include <rex/ui/window.h>

REXCVAR_DEFINE_DOUBLE(ao2_volume, 1.0, "Audio", "Master volume of the game's sound (1 = the game's level)")
    .range(0.0, 1.5);
REXCVAR_DEFINE_BOOL(ao2_audio_mute, false, "Audio", "Mute the game's sound");
REXCVAR_DEFINE_BOOL(ao2_audio_background_mute, false, "Audio",
                    "Mute the game's sound while its window is not in focus");
REXCVAR_DEFINE_DOUBLE(ao2_volume_speech, 1.0, "Audio", "Volume of speech (the game's dialogue buses), 0..1")
    .range(0.0, 1.0);
REXCVAR_DEFINE_DOUBLE(ao2_volume_effects, 1.0, "Audio", "Volume of sound effects (the game's other buses), 0..1")
    .range(0.0, 1.0);
REXCVAR_DEFINE_DOUBLE(ao2_volume_music, 1.0, "Audio", "Volume of music (the game's music bus), 0..1")
    .range(0.0, 1.0);

namespace ao2::audio
{
  namespace
  {
    // --- The master gain: the output stage.
    std::atomic<HWND> g_hwnd{nullptr};

    bool Focused()
    {
      HWND hwnd = g_hwnd.load();
      return !hwnd || GetForegroundWindow() == hwnd;
    }

    struct Applier
    {
      std::atomic<bool> stop{false};
      std::thread thread;

      void Start()
      {
        if (thread.joinable())
        {
          return;
        }
        thread = std::thread([this] {
          float gain = -1.0f;
          while (!stop.load())
          {
            float target = float(UiGain());
            if (REXCVAR_GET(ao2_audio_background_mute) && !Focused())
            {
              target = 0.0f;
            }
            if (gain < 0.0f)
            {
              gain = target; // the first value at once
            }
            else
            {
              constexpr float kStep = 0.067f; // per 10 ms: silence to 1 in 150 ms
              gain = target > gain ? std::min(target, gain + kStep) : std::max(target, gain - kStep);
            }
            rex::audio::SetOutputGain(gain);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
          }
        });
      }

      ~Applier()
      {
        stop = true;
        if (thread.joinable())
        {
          thread.join();
        }
      }
    };
    Applier g_applier;

    // --- Speech, effects, music: the Wwise buses' volume parameters.
    enum Kind : uint8_t
    {
      kSpeech,
      kEffects,
      kMusic,
      kKindCount,
    };

    struct BusParam
    {
      uint32_t id; // the game parameter bound to the bus's volume (Init.bnk)
      Kind kind;
    };
    // The top bus of each group; the buses under them follow (Wwise
    // multiplies down the tree). Bus ids in the comments.
    constexpr BusParam kParams[] = {
        // Music.
        {0x094521E7, kMusic}, // 022F9304
        // Speech.
        {0x423EA402, kSpeech}, // 0E38E66D (in the world)
        {0x103AB66A, kSpeech}, // 2582C0D6
        {0x6BE173E4, kSpeech}, // 1DBCF49F
        {0x0F7E3F77, kSpeech}, // 03D73D88
        // Effects, under 11E34812 (the 2D branch).
        {0xF7741176, kEffects}, // 242D13F0
        {0x44B1C394, kEffects}, // 146C843E
        {0x238E4E17, kEffects}, // 27B893F4
        {0x65CAB39B, kEffects}, // 072D7E40
        {0x96DF30EC, kEffects}, // 24163310
        {0x48588DB1, kEffects}, // 075F6263
        {0xA23F5180, kEffects}, // 1909D5D6
        // Under 337F0A08 (the world).
        {0x5F445978, kEffects}, // 04E56B7A
        {0x60774C2E, kEffects}, // 37C8114B
        {0xA8EDCFF6, kEffects}, // 1787E6F9 (foley, efforts)
        {0x29E4E790, kEffects}, // 1BAC8DEB
        {0xD9A8D1E1, kEffects}, // 0F30C815
        {0x6141531A, kEffects}, // 072ED6C4
        {0x4C8F1681, kEffects}, // 0D857BFF
        // The master's third child.
        {0x1E78AC34, kEffects}, // 17361ED2
    };
    constexpr size_t kParamCount = std::size(kParams);
    constexpr uint32_t kGlobalObject = 0xFFFFFFFF; // AK_INVALID_GAME_OBJECT: every object

    int ParamIndex(uint32_t id)
    {
      for (size_t i = 0; i < kParamCount; ++i)
      {
        if (kParams[i].id == id)
        {
          return int(i);
        }
      }
      return -1;
    }

    double KindLevel(Kind kind)
    {
      switch (kind)
      {
      case kSpeech:
        return REXCVAR_GET(ao2_volume_speech);
      case kEffects:
        return REXCVAR_GET(ao2_volume_effects);
      default:
        return REXCVAR_GET(ao2_volume_music);
      }
    }

    // The game's value moved by `level` (0..1) in dB on the 0..100 curve.
    float Scaled(float value, double level)
    {
      level = std::clamp(level, 0.0, 1.0);
      if (level >= 0.9999)
      {
        return value;
      }
      if (level <= 0.001)
      {
        return 0.0f;
      }
      constexpr double kDbPerUnit = 96.3 / 100.0;
      double moved = value + 20.0 * std::log10(level) / kDbPerUnit;
      return float(std::clamp(moved, 0.0, 100.0));
    }

    // The game's last global value of each parameter, to send again when a
    // slider moves. Game thread only (the mixer and the tick).
    struct Last
    {
      float value = 0.0f;
      bool seen = false;
    };
    std::array<Last, kParamCount> g_last;
    std::array<double, kKindCount> g_sent_level{1.0, 1.0, 1.0};
    std::array<bool, kParamCount> g_logged{};
  } // namespace

  void Attach(rex::ui::Window *window)
  {
    if (window)
    {
      g_hwnd = static_cast<HWND>(window->GetNativeWindowHandle());
    }
    g_applier.Start();
  }

  double UiGain()
  {
    if (REXCVAR_GET(ao2_audio_mute))
    {
      return 0.0;
    }
    return std::clamp(double(REXCVAR_GET(ao2_volume)), 0.0, 1.5);
  }
} // namespace ao2::audio

// AK::SoundEngine::SetRTPCValue(id r3, value f1, game object r5): the bus
// volumes of the three groups moved by their sliders.
extern "C" REX_FUNC(__imp__sub_830D7B60);
static void ScaleBus(PPCContext &ctx)
{
  using namespace ao2::audio;
  int index = ParamIndex(ctx.r3.u32);
  if (index >= 0)
  {
    float value = float(ctx.f1.f64);
    if (ctx.r5.u32 == kGlobalObject)
    {
      g_last[index] = {value, true};
    }
    if (!g_logged[index])
    {
      g_logged[index] = true;
      REXLOG_INFO("audio: bus volume {:08X} = {} (object {:08X})", ctx.r3.u32, value, ctx.r5.u32);
    }
    ctx.f1.f64 = Scaled(value, KindLevel(kParams[index].kind));
  }
}

extern "C" REX_FUNC(sub_830D7B60)
{
  ScaleBus(ctx);
  __imp__sub_830D7B60(ctx, base);
}

#if AO40_HAS_MP
extern "C" REX_FUNC(__imp__mp_sub_82803EB8);
extern "C" REX_FUNC(mp_sub_82803EB8)
{
  ScaleBus(ctx);
  __imp__mp_sub_82803EB8(ctx, base);
}
#endif

namespace ao2::audio
{
  void GameThreadTick(PPCContext &ctx, uint8_t *base)
  {
    bool changed[kKindCount] = {};
    bool any = false;
    for (int k = 0; k < kKindCount; ++k)
    {
      double level = KindLevel(Kind(k));
      if (level != g_sent_level[k])
      {
        g_sent_level[k] = level;
        changed[k] = any = true;
      }
    }
    if (!any)
    {
      return;
    }
    for (size_t i = 0; i < kParamCount; ++i)
    {
      if (!changed[kParams[i].kind] || !g_last[i].seen)
      {
        continue;
      }
      PPCContext saved = ctx;
      ctx.r1.u64 = (ctx.r1.u32 - 1024) & ~15u; // below the caller's frame
      ctx.r3.u64 = kParams[i].id;
      ctx.f1.f64 = Scaled(g_last[i].value, g_sent_level[kParams[i].kind]);
      ctx.r4.u64 = 0;
      ctx.r5.u64 = kGlobalObject;
#if AO40_HAS_MP
      if (ao2::mp::IsVersus())
        __imp__mp_sub_82803EB8(ctx, base);
      else
#endif
        __imp__sub_830D7B60(ctx, base);
      ctx = saved;
    }
  }
} // namespace ao2::audio
