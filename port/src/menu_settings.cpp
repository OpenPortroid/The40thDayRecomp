// menu_settings.cpp - The port's settings in the game's own options menu.
//
// The 40th Day's options screen (AO3Screens.F03_Options, a Scaleform movie)
// has four items: cheats, video (the brightness calibration), control and
// storage. Here:
//
// - Storage goes, as the game itself drops it on the PS3: mIsPS3 set for one
//   initHighlightGroup (which hides the item and leaves it out of the group),
//   then cleared (on the PS3 it also swaps A and B).
// - Four items come after control, in storage's place: DISPLAY, EFFECTS,
//   SOUND and MOUSE. Each
//   is the last game item's clip (a TeaSimpleButton's view whose frames are
//   the states: normal, Highlight, Unhighlight...) duplicated a step further
//   along the list, labelled. They have no TeaControl, so the screen knows
//   nothing of them: the pad's down from the last item, up / down / A on them
//   and the cursor are handled here (as the main menu's exit item,
//   menu_mouse.cpp). The list moves up by half a step for each item past
//   four, so they sit on the dark band as the four did.
// - The pages (VIDEO - the picture - behind the game's video item, which no
//   longer opens the brightness calibration: the port's output brightness
//   replaces it; DISPLAY: resolution, aspect ratio, frame rate; EFFECTS:
//   anti-aliasing, ambient occlusion, depth of field, motion blur, field of
//   view; SOUND; MOUSE) are the control settings screen
//   (AO3Screens.F04_ControlSettings, goToScreen as the control item does):
//   its background, title bar and help bar, with the port's rows in place of
//   its own. A row is a copy of one of the screen's (duplicateMovieClip): a
//   name and a value for a toggle or a choice, a name over the segmented
//   meter for a slider, highlighted with the clip's own frames, so they look
//   and come and go as the game's. The title is written anew (the screen's
//   loops in a clip of its own: hidden, a red dot and a field in its place).
//   Up / down move between the rows, left / right (and the left stick)
//   change the value, a click too (a meter takes a click or a drag). The
//   screen's own A (save) and B (back) stay the game's: A keeps the rows'
//   values, B puts them back as they were when the screen came up.
// - Fields made here (createTextField takes six arguments: through the
//   GFxValue array Invoke, gfx_script.h InvokeN) are in the game's font
//   ($UnitedSans).
// - What changed is written to settings\*.toml when the screen is left:
//   graphics.toml and audio.toml (as the F1 menu writes them) and the mouse
//   keys of mapping.toml (in place). The launcher passes the mouse's
//   sensitivities and Y inversion, the aspect ratio, the render scale and the
//   frame rate's limit and counter as flags, which win over the files; it
//   takes them from mapping.toml and graphics.toml when those are newer than
//   its own settings (Game.ImportGameSettings), so the next start keeps them.
//
// Text: a field made here takes UTF-8 (the fonts have the Cyrillic letters at
// their own codes as well); the html only gives it the format (setting .text
// would drop it, replaceText keeps it). The game's own fields take the game's
// encoding (ao2::lang::GameText).
//
// The pause menu's options (AO3InGameScreens.G07_Options: video, control,
// storage, a report item only online) and control settings
// (G08_ControlSettings) are the same screens with the pause menu's sounds:
// the same here, but its items are each the "moveable" of a holder of their
// own (resizableLeft_N), so the holders are copied, and the list is not
// moved (there is room below).
//
// Screens are found by menu_mouse.cpp (Tick, Mouse); the pad is filtered at
// the end of the XInputGetState hook (input_script.cpp), after the keyboard
// and the scripts have gone into it.

#include "menu_settings.h"
#include "audio_settings.h"
#include "gpu/native/renderer.h"
#include "perf_overlay.h"
#include "ue3_reflect.h"

#include "game_language.h"
#include "gfx_script.h"
#include "settings_store.h"

#include <windows.h>
#include "perf_host.h"
#include <charconv>
#include <bitset>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>

REXCVAR_DECLARE(bool, ao2_vsync);
REXCVAR_DECLARE(double, ao2_native_gpu_resolution_scale);
REXCVAR_DECLARE(std::string, ao2_aspect_ratio);
REXCVAR_DECLARE(bool, ao2_fps_unlock);
REXCVAR_DECLARE(int32_t, ao2_fps_target);
REXCVAR_DECLARE(int32_t, ao2_fps_overlay);
REXCVAR_DECLARE(int32_t, ao2_antialiasing);
REXCVAR_DECLARE(int32_t, ao2_ambient_occlusion);
REXCVAR_DECLARE(bool, ao2_depth_of_field);
REXCVAR_DECLARE(double, ao2_motion_blur);
REXCVAR_DECLARE(double, ao2_fov);
REXCVAR_DECLARE(int32_t, ao2_anisotropy);
REXCVAR_DECLARE(double, ao2_sharpen);
REXCVAR_DECLARE(double, ao2_brightness);
REXCVAR_DECLARE(double, ao2_contrast);
REXCVAR_DECLARE(double, ao2_saturation);
REXCVAR_DECLARE(double, ao2_volume);
REXCVAR_DECLARE(bool, ao2_audio_mute);
REXCVAR_DECLARE(bool, ao2_audio_background_mute);
REXCVAR_DECLARE(double, ao2_volume_speech);
REXCVAR_DECLARE(double, ao2_volume_effects);
REXCVAR_DECLARE(double, ao2_volume_music);
REXCVAR_DECLARE(double, ao2_subtitles_scale);
REXCVAR_DECLARE(bool, ao2_subtitles);
REXCVAR_DECLARE(std::string, ao2_subtitles_language);
REXCVAR_DECLARE(bool, ao2_achievement_notices);
REXCVAR_DECLARE(double, ao2_achievement_sound);
REXCVAR_DECLARE(bool, ao2_story_dlc);
REXCVAR_DECLARE(bool, ao2_auto_skip_cutscenes);
REXCVAR_DECLARE(bool, ao2_mouse_aim);
REXCVAR_DECLARE(bool, ao2_keyboard_prompts);
REXCVAR_DECLARE(double, ao2_mouse_sensitivity);
REXCVAR_DECLARE(double, ao2_mouse_zoom_sensitivity);
REXCVAR_DECLARE(double, ao2_mouse_stick_sensitivity);
REXCVAR_DECLARE(bool, ao2_mouse_invert_y);
REXCVAR_DECLARE(bool, ao2_aim_toggle);
REXCVAR_DECLARE(bool, ao2_mouse_dash_smooth);
REXCVAR_DECLARE(double, ao2_camera_shake);
REXCVAR_DECLARE(bool, ao2_menu_mouse_debug);

REXCVAR_DEFINE_BOOL(ao2_options_pages, true, "Input",
                    "The port's graphics, sound and mouse settings in the game's options menu");

namespace
{
  using namespace ao2::gfx;

  constexpr uint16_t kUp = 0x0001, kDown = 0x0002, kLeft = 0x0004, kRight = 0x0008, kA = 0x1000, kB = 0x2000;
  constexpr int16_t kStickDeadzone = 16000;

  const std::string kScreen = "_root.screen";
  const std::string kGroup = "_root.screen.mHighlightGroup";
  // The main menu's options and control settings, and the pause menu's
  // (the same screens with other sounds; the pause menu's options have no
  // cheats item, a report item shown only online, and each item in a clip of
  // its own).
  const std::string kOptions = "AO3Screens.F03_Options";
  const std::string kControlSettings = "AO3Screens.F04_ControlSettings";
  const std::string kPauseOptions = "AO3InGameScreens.G07_Options";
  const std::string kPauseControlSettings = "AO3InGameScreens.G08_ControlSettings";
  bool IsOptions(const std::string &name) { return name == kOptions || name == kPauseOptions; }
  bool IsControlSettings(const std::string &name) { return name == kControlSettings || name == kPauseControlSettings; }

  // Whether the screens of this poll are the pause menu's.
  bool g_pause = false;

  // The game's video item: main menu cheats, video, control; pause menu
  // video, control (storage dropped in both).
  int VideoItem() { return g_pause ? 0 : 1; }

  // The screens' own sounds.
  const char *SoundItem() { return g_pause ? "Play_UI_PauseMenu_Toggle_01" : "Play_FE_OptionMenu_Toggle"; }
  const char *SoundSelect() { return g_pause ? "Play_UI_PauseMenu_Select_01" : "Play_FE_Gen_Select"; }
  const char *SoundRow() { return g_pause ? "Play_UI_PauseMenu_Toggle_01" : "Play_FE_OptionSettings_Toggle"; }
  const char *SoundValue() { return g_pause ? "Play_UI_PauseMenu_Scroll" : "Play_Fe_Gen_Toggle_Small"; }

  bool Russian() { return ao2::lang::Russian(); }

  // A label in the game's own fields (the game's encoding).
  std::string Text(const char *en, const char *ru) { return Russian() ? ao2::lang::GameText(ru) : std::string(en); }
  // A label in a field made here (UTF-8).
  const char *Utf8(const char *en, const char *ru) { return Russian() ? ru : en; }

  void Debug(const std::string &line)
  {
    if (REXCVAR_GET(ao2_menu_mouse_debug))
    {
      REXLOG_INFO("menu_settings: {}", line);
    }
  }

  std::string LevelPath(const std::string &target)
  {
    std::string out = "_level0";
    for (char c : target)
    {
      out += c == '/' ? '.' : c;
    }
    return out;
  }

  std::string Control(int i) { return kGroup + ".mControls." + std::to_string(i); }

  bool HitTest(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &clip, int32_t x, int32_t y)
  {
    return IsTrue(Invoke(ctx, base, view, clip + ".hitTest", {x, y, 1}));
  }

  void PlaySound(PPCContext &ctx, uint8_t *base, uint32_t view, const char *cue)
  {
    Invoke(ctx, base, view, kScreen + ".playSound", {cue});
  }

  // The index of the group's highlighted control (-1 none).
  int CurrentControl(PPCContext &ctx, uint8_t *base, uint32_t view, int count)
  {
    // By path: the pause menu's item clips all have the same name.
    Value cur = GetVariable(ctx, base, view, kGroup + ".mCurrentControl.mView.mClip._target");
    if (cur.type != kTypeString)
    {
      return -1;
    }
    for (int i = 0; i < count; ++i)
    {
      Value name = GetVariable(ctx, base, view, Control(i) + ".mView.mClip._target");
      if (name.type == kTypeString && name.s == cur.s)
      {
        return i;
      }
    }
    return -1;
  }

  uint32_t Now() { return GetTickCount(); }

  // --- The settings ---------------------------------------------------------

  enum class Kind
  {
    kToggle,
    kChoice,
    kSlider,
  };

  struct Row
  {
    const char *en, *ru;
    const char *tip_en, *tip_ru;
    Kind kind;
    std::function<double()> get;
    std::function<void(double)> set;
    // kChoice: the values and their names; kSlider: the range and the step,
    // shown as a percentage when `percent`, else as a whole number when
    // `whole`, else with two decimals.
    std::vector<double> values;
    std::vector<std::pair<const char *, const char *>> names;
    double lo = 0.0, hi = 1.0, step = 0.05;
    bool percent = true;
    bool whole = false;
  };

  enum PageId
  {
    kGraphics, // on the game's video screen
    kDisplay,
    kEffects,
    kSound,
    kMouse,
    kGameplay,
    kPageCount
  };
  constexpr int kItemCount = 5;

  struct Page
  {
    const char *item_en, *item_ru; // the options item (kSound, kMouse)
    const char *title_en, *title_ru;
    std::vector<Row> rows;
  };

  Row Toggle(const char *en, const char *ru, const char *tip_en, const char *tip_ru, std::function<bool()> get,
             std::function<void(bool)> set)
  {
    Row r{en, ru, tip_en, tip_ru, Kind::kToggle};
    r.get = [get] { return get() ? 1.0 : 0.0; };
    r.set = [set](double v) { set(v >= 0.5); };
    return r;
  }

  Row Slider(const char *en, const char *ru, const char *tip_en, const char *tip_ru, std::function<double()> get,
             std::function<void(double)> set, double lo, double hi, double step, bool percent = true)
  {
    Row r{en, ru, tip_en, tip_ru, Kind::kSlider, std::move(get), std::move(set)};
    r.lo = lo;
    r.hi = hi;
    r.step = step;
    r.percent = percent;
    return r;
  }

  Row Choice(const char *en, const char *ru, const char *tip_en, const char *tip_ru, std::function<double()> get,
             std::function<void(double)> set, std::vector<double> values,
             std::vector<std::pair<const char *, const char *>> names)
  {
    Row r{en, ru, tip_en, tip_ru, Kind::kChoice, std::move(get), std::move(set)};
    r.values = std::move(values);
    r.names = std::move(names);
    return r;
  }

  // The launcher's aspect ratios (ao2_aspect_ratio): a choice's value is the index.
  constexpr const char *kAspects[] = {"auto", "16:10", "16:9", "21:9"};
  constexpr int kAspectCount = int(sizeof(kAspects) / sizeof(kAspects[0]));

#define AO2_GET(cvar) [] { return double(REXCVAR_GET(cvar)); }
#define AO2_SET(cvar) [](double v) { REXCVAR_SET(cvar, v); }
#define AO2_GET_BOOL(cvar) [] { return bool(REXCVAR_GET(cvar)); }
#define AO2_SET_BOOL(cvar) [](bool v) { REXCVAR_SET(cvar, v); }

  const std::array<Page, kPageCount> &Pages()
  {
    static const std::array<Page, kPageCount> pages = [] {
      std::array<Page, kPageCount> p{};
      Row aniso{"ANISOTROPIC FILTERING", "АНИЗОТР. ФИЛЬТРАЦИЯ",
                "Sharper textures seen at an angle: floors, roads, far walls. x16 costs next to nothing on a modern card.",
                "Чёткость текстур под углом: пол, дороги, дальние стены. x16 почти ничего не стоит современной видеокарте.",
                Kind::kChoice};
      aniso.get = [] { return double(REXCVAR_GET(ao2_anisotropy)); };
      aniso.set = [](double v) { REXCVAR_SET(ao2_anisotropy, int32_t(v)); };
      aniso.values = {0, 2, 4, 8, 16};
      aniso.names = {{"Game", "Игра"}, {"x2", "x2"}, {"x4", "x4"}, {"x8", "x8"}, {"x16", "x16"}};
      p[kGraphics] = Page{
          nullptr, nullptr, "VIDEO SETTINGS", "НАСТРОЙКИ ВИДЕО",
          {aniso,
           Slider("SHARPENING", "РЕЗКОСТЬ", "Contrast adaptive sharpening over the whole picture. 0% is the game's look.",
                  "Адаптивное повышение резкости всей картинки. 0% - как в игре.", AO2_GET(ao2_sharpen),
                  AO2_SET(ao2_sharpen), 0.0, 1.0, 0.05),
           Slider("OUTPUT BRIGHTNESS", "ЯРКОСТЬ ВЫВОДА",
                  "The finished picture's brightness, over the game's calibration on the left. 100% leaves it alone.",
                  "Яркость готовой картинки поверх калибровки игры слева. 100% - без изменений.",
                  AO2_GET(ao2_brightness), AO2_SET(ao2_brightness), 0.5, 2.0, 0.05),
           Slider("CONTRAST", "КОНТРАСТ", "The gap between dark and light. 100% is the game's.",
                  "Разница между тёмным и светлым. 100% - как в игре.", AO2_GET(ao2_contrast), AO2_SET(ao2_contrast),
                  0.5, 1.5, 0.05),
           Slider("COLOUR SATURATION", "НАСЫЩЕННОСТЬ", "How strong the colours are: 0% is black and white, 100% the game's.",
                  "Сила цвета: 0% - чёрно-белая картинка, 100% - как в игре.", AO2_GET(ao2_saturation),
                  AO2_SET(ao2_saturation), 0.0, 2.0, 0.05)}};
      Row aspect = Choice(
          "ASPECT RATIO", "СООТНОШЕНИЕ СТОРОН",
          "Shape of the picture; Auto follows the window.",
          "Форма картинки; «Авто» - по окну.",
          [] {
            const std::string &now = REXCVAR_GET(ao2_aspect_ratio);
            for (int i = 0; i < kAspectCount; ++i)
            {
              if (now == kAspects[i])
              {
                return double(i);
              }
            }
            return 0.0;
          },
          [](double v) { REXCVAR_SET(ao2_aspect_ratio, std::string(kAspects[std::clamp(int(v), 0, kAspectCount - 1)])); },
          {0, 1, 2, 3}, {{"AUTO", "АВТО"}, {"16:10", "16:10"}, {"16:9", "16:9"}, {"21:9", "21:9"}});
      Row fps = Slider("FPS LIMIT", "ПРЕДЕЛ FPS", "The highest frame rate; the game's own speed does not depend on it.",
                       "Наибольшая частота кадров; скорость самой игры от неё не зависит.",
                       AO2_GET(ao2_fps_target), [](double v) { REXCVAR_SET(ao2_fps_target, int32_t(v)); },
                       30.0, 360.0, 1.0, false);
      fps.whole = true;
      p[kDisplay] = Page{
          "DISPLAY", "ЭКРАН", "DISPLAY SETTINGS", "НАСТРОЙКИ ЭКРАНА",
          {Slider("RENDER SCALE", "МАСШТАБ РЕНДЕРА",
                  "The internal render scale. 1.00 is the console's 720p.",
                  "Внутренний масштаб рендера. 1.00 — консольные 720p.",
                  AO2_GET(ao2_native_gpu_resolution_scale), AO2_SET(ao2_native_gpu_resolution_scale),
                  1.0, 4.0, 0.25, false),
           aspect,
           Toggle("UNLOCKED FPS", "БЕЗ ЛИМИТА 30 FPS", "Allow the game to run above 30 FPS.",
                  "Разрешает игре работать выше 30 FPS.", AO2_GET_BOOL(ao2_fps_unlock), AO2_SET_BOOL(ao2_fps_unlock)),
           fps,
           Choice("FPS COUNTER", "СЧЁТЧИК FPS", "The frame rate in the corner; Detailed adds frame times and the load.",
                  "Частота кадров в углу; «Подробно» добавляет время кадра и нагрузку.", AO2_GET(ao2_fps_overlay),
                  [](double v) { REXCVAR_SET(ao2_fps_overlay, int32_t(v)); }, {0, 1, 2},
                  {{"OFF", "ВЫКЛ"}, {"FPS", "FPS"}, {"DETAILED", "ПОДРОБНО"}}),
           Toggle("VERTICAL SYNC", "ВЕРТ. СИНХРОНИЗАЦИЯ",
                  "Frames follow the monitor's refresh: no tearing, a little more input delay.",
                  "Кадры идут в такт с монитором: без разрывов картинки, но с чуть большей задержкой.",
                  AO2_GET_BOOL(ao2_vsync), AO2_SET_BOOL(ao2_vsync))}};
      Row fov = Slider("FIELD OF VIEW", "ПОЛЕ ЗРЕНИЯ",
                       "The camera's horizontal angle on foot, 70 is the game's. Aiming widens alike; scenes keep theirs.",
                       "Горизонтальный угол камеры пешком, 70 - как в игре. Прицел расширяется так же; ролики не меняются.",
                       AO2_GET(ao2_fov), AO2_SET(ao2_fov), 50.0, 120.0, 1.0, false);
      fov.whole = true;
      p[kEffects] = Page{
          "EFFECTS", "ЭФФЕКТЫ", "EFFECTS SETTINGS", "НАСТРОЙКИ ЭФФЕКТОВ",
          {Choice("ANTI-ALIASING", "СГЛАЖИВАНИЕ",
                  "Smooths stepped edges. Game: its own edge blur; FXAA: the port's, sharper, the HUD left alone.",
                  "Сглаживает «лесенку». Игра: собственное размытие краёв; FXAA: сглаживание порта, чётче, HUD не трогает.",
                  AO2_GET(ao2_antialiasing), [](double v) { REXCVAR_SET(ao2_antialiasing, int32_t(v)); }, {0, 1, 2},
                  {{"OFF", "ВЫКЛ"}, {"GAME", "ИГРА"}, {"FXAA", "FXAA"}}),
           Choice("AMBIENT OCCLUSION", "ЗАТЕНЕНИЕ (AO)",
                  "Soft shadows in corners and under objects (the port's; the console had none). Costs some GPU time.",
                  "Мягкие тени в углах и под предметами (своё у порта, на консоли его нет). Немного нагружает видеокарту.",
                  AO2_GET(ao2_ambient_occlusion), [](double v) { REXCVAR_SET(ao2_ambient_occlusion, int32_t(v)); },
                  {0, 1, 2}, {{"OFF", "ВЫКЛ"}, {"NORMAL", "ОБЫЧНОЕ"}, {"STRONG", "СИЛЬНОЕ"}}),
           Toggle("DEPTH OF FIELD", "ГЛУБИНА РЕЗКОСТИ",
                  "The game's blur in front of and behind the focus: when aiming and in the scenes.",
                  "Размытие игры перед фокусом и за ним: при прицеливании и в роликах.",
                  AO2_GET_BOOL(ao2_depth_of_field), AO2_SET_BOOL(ao2_depth_of_field)),
           Slider("MOTION BLUR", "РАЗМЫТИЕ В ДВИЖЕНИИ", "The game's blur of fast camera moves. 100% is the game's, 0% is off.",
                  "Размытие игры при быстрых движениях камеры. 100% - как в игре, 0% - выкл.", AO2_GET(ao2_motion_blur),
                  AO2_SET(ao2_motion_blur), 0.0, 2.0, 0.1),
           fov}};
      p[kSound] = Page{
          "SOUND", "ЗВУК", "SOUND SETTINGS", "НАСТРОЙКИ ЗВУКА",
          {Slider("VOLUME", "ГРОМКОСТЬ", "The game's whole sound. Above 100% loud peaks are cut.",
                  "Весь звук игры. Выше 100% громкие пики срезаются.", AO2_GET(ao2_volume), AO2_SET(ao2_volume), 0.0,
                  1.5, 0.05),
           Slider("SPEECH", "РЕЧЬ", "Dialogue, the scenes' lines and the radio.", "Диалоги, реплики в сценах и рация.",
                  AO2_GET(ao2_volume_speech), AO2_SET(ao2_volume_speech), 0.0, 1.0, 0.05),
           Slider("SOUND EFFECTS", "ЗВУКОВЫЕ ЭФФЕКТЫ", "Shots, explosions, steps, the world and the menus' sounds.",
                  "Выстрелы, взрывы, шаги, окружение и звуки меню.", AO2_GET(ao2_volume_effects),
                  AO2_SET(ao2_volume_effects), 0.0, 1.0, 0.05),
           Slider("MUSIC", "МУЗЫКА", "The score and the stingers.", "Саундтрек и музыкальные акценты.",
                  AO2_GET(ao2_volume_music), AO2_SET(ao2_volume_music), 0.0, 1.0, 0.05),
           Toggle("MUTE", "БЕЗ ЗВУКА", "No sound at all.", "Звук полностью выключен.", AO2_GET_BOOL(ao2_audio_mute),
                  AO2_SET_BOOL(ao2_audio_mute)),
           Toggle("MUTE IN THE BACKGROUND", "БЕЗ ЗВУКА В ФОНЕ",
                  "The sound fades out while the game's window is not in focus (Alt+Tab).",
                  "Звук затихает, пока окно игры не в фокусе (Alt+Tab).", AO2_GET_BOOL(ao2_audio_background_mute),
                  AO2_SET_BOOL(ao2_audio_background_mute)) }};
      constexpr const char *subtitle_codes[] = {"auto", "ru", "en"};
      p[kGameplay] = Page{
          "GAMEPLAY", "ИГРА", "GAMEPLAY SETTINGS", "НАСТРОЙКИ ИГРЫ",
          {Toggle("SUBTITLES", "СУБТИТРЫ", "Shows subtitles for dialogue.", "Показывает субтитры к репликам.",
                  AO2_GET_BOOL(ao2_subtitles), AO2_SET_BOOL(ao2_subtitles)),
           Choice("SUBTITLE LANGUAGE", "ЯЗЫК СУБТИТРОВ", "Auto follows Windows' language.", "«Авто» — как в Windows.",
                  [subtitle_codes] {
                    const auto current = REXCVAR_GET(ao2_subtitles_language);
                    return current == subtitle_codes[1] ? 1.0 : current == subtitle_codes[2] ? 2.0 : 0.0;
                  },
                  [subtitle_codes](double v) { REXCVAR_SET(ao2_subtitles_language, std::string(subtitle_codes[int(v)])); },
                  {0, 1, 2}, {{"AUTO", "АВТО"}, {"RUSSIAN", "РУССКИЙ"}, {"ENGLISH", "АНГЛИЙСКИЙ"}}),
           Choice("SUBTITLE SIZE", "РАЗМЕР СУБТИТРОВ", "The size of the voice lines' subtitles.",
                  "Размер текста субтитров к репликам.", AO2_GET(ao2_subtitles_scale), AO2_SET(ao2_subtitles_scale),
                  {0.8, 1.0, 1.3}, {{"SMALL", "МАЛЕНЬКИЕ"}, {"MEDIUM", "СРЕДНИЕ"}, {"LARGE", "БОЛЬШИЕ"}}),
           Toggle("ACHIEVEMENT NOTICES", "УВЕДОМЛ. О ДОСТИЖЕНИЯХ", "Shows a notice when an achievement unlocks.",
                  "Показывает уведомление при открытии достижения.", AO2_GET_BOOL(ao2_achievement_notices),
                  AO2_SET_BOOL(ao2_achievement_notices)),
           Toggle("DLC AFTER CHAPTER 5", "DLC ПОСЛЕ ГЛАВЫ 5", "DLC conflicts with the main story and breaks its continuity. Online, both players must have DLC and enable this option.",
                  "Главы DLC противоречат сюжету и нарушают логику повествования. В сети обоим игрокам нужны DLC и включённая опция.",
                  AO2_GET_BOOL(ao2_story_dlc), AO2_SET_BOOL(ao2_story_dlc)),
           Toggle("SKIP CUTSCENES", "ПРОПУСКАТЬ РОЛИКИ", "Skips skippable cutscenes automatically.",
                  "Автоматически пропускает ролики, которые можно пропустить.", AO2_GET_BOOL(ao2_auto_skip_cutscenes),
                  AO2_SET_BOOL(ao2_auto_skip_cutscenes)),
           Toggle("KEYBOARD PROMPTS", "ПОДСКАЗКИ КЛАВИШ", "Shows keyboard prompts when using keyboard and mouse.",
                  "Показывает подсказки клавиш при игре с клавиатуры и мыши.", AO2_GET_BOOL(ao2_keyboard_prompts),
                  AO2_SET_BOOL(ao2_keyboard_prompts)),
           Toggle("MOUSE AIMING", "ПРИЦЕЛИВАНИЕ МЫШЬЮ", "Turns the camera directly with the mouse.",
                  "Мышь поворачивает камеру напрямую.", AO2_GET_BOOL(ao2_mouse_aim), AO2_SET_BOOL(ao2_mouse_aim)),
           Slider("NOTICE SOUND", "ЗВУК УВЕДОМЛЕНИЯ", "Adjusts the achievement notification volume.",
                  "Громкость звука уведомления о достижении.", AO2_GET(ao2_achievement_sound),
                  AO2_SET(ao2_achievement_sound), 0.0, 1.0, 0.01)}};
      p[kMouse] = Page{
          "MOUSE", "МЫШЬ", "MOUSE SETTINGS", "НАСТРОЙКИ МЫШИ",
          {Slider("SENSITIVITY", "ЧУВСТВИТЕЛЬНОСТЬ", "How fast the mouse turns the camera.",
                  "Как быстро мышь поворачивает камеру.", AO2_GET(ao2_mouse_sensitivity),
                  AO2_SET(ao2_mouse_sensitivity), 0.1, 10.0, 0.01, false),
           Slider("ZOOMED SENSITIVITY", "ЧУВСТВИТЕЛЬНОСТЬ В ПРИЦЕЛЕ",
                  "Mouse speed while aiming, against the normal speed.",
                  "Скорость мыши при прицеливании относительно обычной.", AO2_GET(ao2_mouse_zoom_sensitivity),
                  AO2_SET(ao2_mouse_zoom_sensitivity), 0.1, 3.0, 0.01, false),
           Slider("TURRET SENSITIVITY", "ЧУВСТВ. ТУРЕЛИ", "Adjusts how fast the turret turns when you move the mouse.",
                  "Настраивает скорость поворота турели при движении мышью.", AO2_GET(ao2_mouse_stick_sensitivity),
                  AO2_SET(ao2_mouse_stick_sensitivity), 0.25, 3.0, 0.01, false),
           Toggle("INVERT Y-AXIS", "ИНВЕРСИЯ ОСИ Y", "Moving the mouse up looks down.", "Мышь вверх - взгляд вниз.",
                  AO2_GET_BOOL(ao2_mouse_invert_y), AO2_SET_BOOL(ao2_mouse_invert_y)),
           Toggle("TOGGLE AIM", "ПРИЦЕЛ ПО ЩЕЛЧКУ", "A click aims, the next one stops; off: aim while held.",
                  "Щелчок - прицел, следующий - отмена; выкл.: целиться, пока кнопка зажата.",
                  AO2_GET_BOOL(ao2_aim_toggle), AO2_SET_BOOL(ao2_aim_toggle)),
           Toggle("SMOOTH CAMERA ON THE RUN", "ПЛАВНАЯ КАМЕРА НА БЕГУ", "The camera turns smoothly while sprinting.",
                  "Камера поворачивается плавно во время бега.", AO2_GET_BOOL(ao2_mouse_dash_smooth),
                  AO2_SET_BOOL(ao2_mouse_dash_smooth)),
           Slider("CAMERA SHAKE", "ТРЯСКА ЭКРАНА", "Shake from shots and explosions. 100% is the game's.",
                  "Тряска от выстрелов и взрывов. 100% - как в игре.", AO2_GET(ao2_camera_shake),
                  AO2_SET(ao2_camera_shake), 0.0, 1.0, 0.01)}};
      // As the game's screen: the rows with a value first, the meters after.
      for (Page &page : p)
      {
        std::stable_partition(page.rows.begin(), page.rows.end(), [](const Row &r) { return r.kind != Kind::kSlider; });
      }
      return p;
    }();
    return pages;
  }

#undef AO2_GET
#undef AO2_SET
#undef AO2_GET_BOOL
#undef AO2_SET_BOOL

  int ChoiceIndex(const Row &r)
  {
    double v = r.get();
    int best = 0;
    for (size_t i = 0; i < r.values.size(); ++i)
    {
      if (std::fabs(r.values[i] - v) < std::fabs(r.values[best] - v))
      {
        best = int(i);
      }
    }
    return best;
  }

  // The value as shown (UTF-8).
  std::string ValueText(const Row &r)
  {
    char buf[32];
    switch (r.kind)
    {
    case Kind::kToggle:
      return r.get() >= 0.5 ? Utf8("ON", "ВКЛ") : Utf8("OFF", "ВЫКЛ");
    case Kind::kChoice:
    {
      const auto &name = r.names[size_t(ChoiceIndex(r))];
      return Utf8(name.first, name.second);
    }
    case Kind::kSlider:
      if (r.percent)
      {
        std::snprintf(buf, sizeof(buf), "%.6g%%", r.get() * 100.0);
      }
      else if (r.whole)
      {
        std::snprintf(buf, sizeof(buf), "%d", int(std::lround(r.get())));
      }
      else
      {
        std::snprintf(buf, sizeof(buf), "%.6g", r.get());
      }
      return buf;
    }
    return {};
  }

  double Fraction(const Row &r) { return std::clamp((r.get() - r.lo) / (r.hi - r.lo), 0.0, 1.0); }

  // A step left or right (`wrap`: past the end comes the start).
  void Step(const Row &r, int dir, bool wrap)
  {
    switch (r.kind)
    {
    case Kind::kToggle:
      r.set(r.get() >= 0.5 ? 0.0 : 1.0);
      break;
    case Kind::kChoice:
    {
      int n = int(r.values.size());
      int i = ChoiceIndex(r) + dir;
      i = wrap ? (i + n) % n : std::clamp(i, 0, n - 1);
      r.set(r.values[size_t(i)]);
      break;
    }
    case Kind::kSlider:
    {
      double v = std::round(r.get() / r.step) * r.step + dir * r.step;
      r.set(std::clamp(v, r.lo, r.hi));
      break;
    }
    }
  }

  void SetFraction(const Row &r, double f)
  {
    double v = r.lo + std::clamp(f, 0.0, 1.0) * (r.hi - r.lo);
    r.set(std::clamp(std::round(v / r.step) * r.step, r.lo, r.hi));
  }

  // --- Saving ---------------------------------------------------------------

  std::string Num(double v)
  {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.9g", v);
    return buf;
  }
  std::string Bool(bool v) { return v ? "true" : "false"; }

  portsettings::Values PageValues(int page, bool mapping = false)
  {
    switch (page)
    {
    case kGraphics:
      return {{"ao2_anisotropy", std::to_string(int(REXCVAR_GET(ao2_anisotropy)))},
              {"ao2_sharpen", Num(REXCVAR_GET(ao2_sharpen))},
              {"ao2_brightness", Num(REXCVAR_GET(ao2_brightness))},
              {"ao2_contrast", Num(REXCVAR_GET(ao2_contrast))},
              {"ao2_saturation", Num(REXCVAR_GET(ao2_saturation))}};
    case kDisplay:
      return {{"ao2_native_gpu_resolution_scale", Num(REXCVAR_GET(ao2_native_gpu_resolution_scale))},
              {"ao2_aspect_ratio", "\"" + std::string(REXCVAR_GET(ao2_aspect_ratio)) + "\""},
              {"ao2_fps_unlock", Bool(REXCVAR_GET(ao2_fps_unlock))},
              {"ao2_fps_target", std::to_string(int(REXCVAR_GET(ao2_fps_target)))},
              {"ao2_fps_overlay", std::to_string(int(REXCVAR_GET(ao2_fps_overlay)))},
              {"ao2_vsync", Bool(REXCVAR_GET(ao2_vsync))}};
    case kEffects:
      return {{"ao2_antialiasing", std::to_string(int(REXCVAR_GET(ao2_antialiasing)))},
              {"ao2_ambient_occlusion", std::to_string(int(REXCVAR_GET(ao2_ambient_occlusion)))},
              {"ao2_depth_of_field", Bool(REXCVAR_GET(ao2_depth_of_field))},
              {"ao2_motion_blur", Num(REXCVAR_GET(ao2_motion_blur))},
              {"ao2_fov", std::to_string(int(std::lround(REXCVAR_GET(ao2_fov))))}};
    case kSound:
      return {{"ao2_volume", Num(REXCVAR_GET(ao2_volume))},
              {"ao2_audio_mute", Bool(REXCVAR_GET(ao2_audio_mute))},
              {"ao2_audio_background_mute", Bool(REXCVAR_GET(ao2_audio_background_mute))},
              {"ao2_volume_speech", Num(REXCVAR_GET(ao2_volume_speech))},
              {"ao2_volume_effects", Num(REXCVAR_GET(ao2_volume_effects))},
              {"ao2_volume_music", Num(REXCVAR_GET(ao2_volume_music))}};
    case kGameplay:
      if (mapping)
        return {{"ao2_auto_skip_cutscenes", Bool(REXCVAR_GET(ao2_auto_skip_cutscenes))},
                {"ao2_story_dlc", Bool(REXCVAR_GET(ao2_story_dlc))},
                {"ao2_keyboard_prompts", Bool(REXCVAR_GET(ao2_keyboard_prompts))},
                {"ao2_mouse_aim", Bool(REXCVAR_GET(ao2_mouse_aim))}};
      return {{"ao2_subtitles", Bool(REXCVAR_GET(ao2_subtitles))},
              {"ao2_subtitles_language", "\"" + std::string(REXCVAR_GET(ao2_subtitles_language)) + "\""},
              {"ao2_subtitles_scale", Num(REXCVAR_GET(ao2_subtitles_scale))},
              {"ao2_achievement_notices", Bool(REXCVAR_GET(ao2_achievement_notices))},
              {"ao2_achievement_sound", Num(REXCVAR_GET(ao2_achievement_sound))}};
    case kMouse:
      return {{"ao2_mouse_sensitivity", Num(REXCVAR_GET(ao2_mouse_sensitivity))},
              {"ao2_mouse_zoom_sensitivity", Num(REXCVAR_GET(ao2_mouse_zoom_sensitivity))},
              {"ao2_mouse_stick_sensitivity", Num(REXCVAR_GET(ao2_mouse_stick_sensitivity))},
              {"ao2_mouse_invert_y", Bool(REXCVAR_GET(ao2_mouse_invert_y))},
              {"ao2_aim_toggle", Bool(REXCVAR_GET(ao2_aim_toggle))},
              {"ao2_mouse_dash_smooth", Bool(REXCVAR_GET(ao2_mouse_dash_smooth))},
              {"ao2_camera_shake", Num(REXCVAR_GET(ao2_camera_shake))}};
    }
    return {};
  }

  // --- The pad --------------------------------------------------------------

  // The directions and A as pressed this poll (`edges`), and with the held
  // arrows repeating (`Update`'s result); the left stick counts as the arrows.
  struct Presses
  {
    uint16_t prev = 0, edges = 0;
    uint32_t since[4] = {}, last[4] = {};

    uint16_t Update(uint16_t now)
    {
      edges = uint16_t(now & ~prev);
      uint16_t pressed = edges;
      uint32_t t = Now();
      for (int i = 0; i < 4; ++i)
      {
        uint16_t bit = uint16_t(1u << i);
        if (edges & bit)
        {
          since[i] = last[i] = t;
        }
        else if ((now & bit) && t - since[i] > 350 && t - last[i] > (i >= 2 ? 70u : 140u))
        {
          last[i] = t;
          pressed |= bit;
        }
      }
      prev = now;
      return pressed;
    }
  } g_presses;

  int16_t LoadS16(const uint8_t *p) { return int16_t(uint16_t(p[0] << 8 | p[1])); }

  // --- Drawing in the movie -------------------------------------------------

  // A one line text field in the game's font; `align`: "left", "center" or
  // "right"; `wrap`: several lines in its width.
  std::string MakeField(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &parent,
                        const std::string &name, int depth, int x, int y, int w, int h, int size, int color,
                        const char *align, const std::string &text, bool wrap = false, const char *font = "$UnitedSans")
  {
    InvokeN(ctx, base, view, parent + ".createTextField", {name.c_str(), depth, x, y, w, h});
    std::string f = parent + "." + name;
    SetNumber(ctx, base, view, f + "._width", w);
    SetNumber(ctx, base, view, f + "._height", h);
    SetBool(ctx, base, view, f + ".embedFonts", true);
    SetBool(ctx, base, view, f + ".selectable", false);
    if (wrap)
    {
      SetBool(ctx, base, view, f + ".multiline", true);
      SetBool(ctx, base, view, f + ".wordWrap", true);
    }
    SetBool(ctx, base, view, f + ".html", true);
    char html[256];
    std::snprintf(html, sizeof(html), "<p align=\"%s\"><font face=\"%s\" size=\"%d\" color=\"#%06X\">X</font></p>",
                  align, font, size, unsigned(color));
    SetString(ctx, base, view, f + ".htmlText", html);
    InvokeN(ctx, base, view, f + ".replaceText", {0, 1, text.empty() ? " " : text.c_str()});
    return f;
  }

  // --- The options items ----------------------------------------------------

  constexpr int kItemDepth = 3101;

  struct Items
  {
    uint32_t object = 0;
    std::string source;              // the last game item's clip (its holder in the pause menu)
    std::string clips[kItemCount];   // the port's items (moved)
    std::string inner;               // the button clip in an item ("" or ".moveable")
    double dx = 0.0, dy = 0.0;       // a step down the list
    int count = 0;                   // the game's items
    int highlighted = -1;            // the port's item highlighted
    int tries = 0;
    uint32_t next_look = 0;
  } g_items;

  // Which item to come back to from a page, and the page asked for.
  int g_return_item = -1;
  int g_pending_page = -1;

  constexpr PageId ItemPage(int k)
  {
    constexpr PageId kPages[kItemCount] = {kDisplay, kEffects, kSound, kMouse, kGameplay};
    return kPages[k];
  }

  void ItemsMake(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    int n = int(Number(ctx, base, view, kGroup + ".mControls.length", 0.0));
    // Storage: the main menu's fourth item, the pause menu's third (its
    // clip, resizableLeft_4, is hidden once dropped).
    bool storage = g_pause ? IsTrue(GetVariable(ctx, base, view, "_level0.resizableLeft_4.moveable._visible")) && n >= 3
                           : n == 4;
    if (storage)
    {
      // Storage out, as on the PS3 (initHighlightGroup highlights the
      // selection's index: kept within the items left).
      SetNumber(ctx, base, view, kScreen + ".mCurrentSelection",
                std::min(double(n - 2), Number(ctx, base, view, kScreen + ".mCurrentSelection", 0.0)));
      SetBool(ctx, base, view, kScreen + ".mIsPS3", true);
      Invoke(ctx, base, view, kScreen + ".initHighlightGroup", {});
      SetBool(ctx, base, view, kScreen + ".mIsPS3", false);
      n = int(Number(ctx, base, view, kGroup + ".mControls.length", 0.0));
      Debug("storage item dropped, " + std::to_string(n) + " left");
    }
    auto clip_of = [&](int i) {
      Value t = GetVariable(ctx, base, view, Control(i) + ".mView.mClip._target");
      return t.type == kTypeString ? LevelPath(t.s) : std::string();
    };
    std::string last = n >= 2 ? clip_of(n - 1) : std::string(), prev = n >= 2 ? clip_of(n - 2) : std::string();
    // The pause menu's items are each the "moveable" of a holder of its own
    // (resizableLeft_2, _3...): the holders are what is placed and copied.
    std::string inner;
    const std::string kMoveable = ".moveable";
    if (g_pause && last.size() > kMoveable.size() && prev.size() > kMoveable.size() &&
        last.compare(last.size() - kMoveable.size(), kMoveable.size(), kMoveable) == 0 &&
        prev.compare(prev.size() - kMoveable.size(), kMoveable.size(), kMoveable) == 0)
    {
      last.resize(last.size() - kMoveable.size());
      prev.resize(prev.size() - kMoveable.size());
      inner = kMoveable;
    }
    size_t dot = last.rfind('.');
    if (last.empty() || prev.empty() || dot == std::string::npos)
    {
      return;
    }
    g_items.dx = Number(ctx, base, view, last + "._x", 0.0) - Number(ctx, base, view, prev + "._x", 0.0);
    g_items.dy = Number(ctx, base, view, last + "._y", 0.0) - Number(ctx, base, view, prev + "._y", 0.0);
    if (std::fabs(g_items.dy) < 20.0 || std::fabs(g_items.dy) > 120.0)
    {
      Debug("options items: odd step " + std::to_string(g_items.dy));
      return;
    }
    g_items.source = last;
    g_items.inner = inner;
    g_items.count = n;
    std::string list = last.substr(0, dot);
    if (!g_pause)
    {
      // The list ("moveable", placed once and moved only by the screen's
      // script) half a step up for each item past four, so they sit on the
      // dark band as four did. The pause menu's has room below.
      double up = std::max(0, n + kItemCount - 4) / 2.0;
      SetNumber(ctx, base, view, list + "._x", Number(ctx, base, view, list + "._x", 0.0) - g_items.dx * up);
      SetNumber(ctx, base, view, list + "._y", Number(ctx, base, view, list + "._y", 0.0) - g_items.dy * up);
    }
    for (int k = 0; k < kItemCount; ++k)
    {
      std::string name = "portOptionsItem" + std::to_string(k);
      Invoke(ctx, base, view, last + ".duplicateMovieClip", {name.c_str(), kItemDepth + k});
      g_items.clips[k] = list + "." + name;
      Invoke(ctx, base, view, g_items.clips[k] + inner + ".gotoAndStop", {"normal"});
    }
    Debug("options items made after " + last);
  }

  // Each poll: the items follow the last game item (the screen's intro moves
  // it), and keep their labels.
  void ItemsFollow(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    double x = Number(ctx, base, view, g_items.source + "._x", 0.0);
    double y = Number(ctx, base, view, g_items.source + "._y", 0.0);
    Value alpha = GetVariable(ctx, base, view, g_items.source + "._alpha");
    // The pause menu's intro moves the button clip in its holder.
    const std::string &in = g_items.inner;
    Value in_x, in_y, in_alpha;
    if (!in.empty())
    {
      in_x = GetVariable(ctx, base, view, g_items.source + in + "._x");
      in_y = GetVariable(ctx, base, view, g_items.source + in + "._y");
      in_alpha = GetVariable(ctx, base, view, g_items.source + in + "._alpha");
    }
    for (int k = 0; k < kItemCount; ++k)
    {
      const std::string &c = g_items.clips[k];
      SetNumber(ctx, base, view, c + "._x", x + (k + 1) * g_items.dx);
      SetNumber(ctx, base, view, c + "._y", y + (k + 1) * g_items.dy);
      if (alpha.type == kTypeNumber)
      {
        SetNumber(ctx, base, view, c + "._alpha", alpha.n);
      }
      if (in_x.type == kTypeNumber && in_y.type == kTypeNumber)
      {
        SetNumber(ctx, base, view, c + in + "._x", in_x.n);
        SetNumber(ctx, base, view, c + in + "._y", in_y.n);
      }
      if (in_alpha.type == kTypeNumber)
      {
        SetNumber(ctx, base, view, c + in + "._alpha", in_alpha.n);
      }
    }
    if (int32_t(Now() - g_items.next_look) < 0)
    {
      return;
    }
    g_items.next_look = Now() + 250;
    for (int k = 0; k < kItemCount; ++k)
    {
      // The label: the text sprite on the item's first depth, its third in the
      // pause menu (the first holds the flicker), made anew as the state
      // frames play, so looked up each time.
      Value inst = Invoke(ctx, base, view, g_items.clips[k] + g_items.inner + ".getInstanceAtDepth",
                          {g_pause ? -16381 : -16383});
      if (inst.type != kTypeString)
      {
        continue;
      }
      const Page &p = Pages()[size_t(ItemPage(k))];
      std::string want = Text(p.item_en, p.item_ru);
      Value now = GetVariable(ctx, base, view, inst.s + ".text_txt.text");
      if (now.type == kTypeString && now.s != want)
      {
        SetString(ctx, base, view, inst.s + ".text_txt.text", want);
      }
    }
  }

  void ItemHighlight(PPCContext &ctx, uint8_t *base, uint32_t view, int k)
  {
    if (k == g_items.highlighted)
    {
      return;
    }
    if (g_items.highlighted >= 0)
    {
      Invoke(ctx, base, view, g_items.clips[g_items.highlighted] + g_items.inner + ".gotoAndPlay", {"Unhighlight"});
    }
    g_items.highlighted = k;
    if (k >= 0)
    {
      Invoke(ctx, base, view, g_items.clips[k] + g_items.inner + ".gotoAndPlay", {"Highlight"});
      // The screen's own highlight off, through its control's state (the
      // group is left without a current control): only playing its clip's
      // Unhighlight left the state on, and the screen's view played the
      // highlight again.
      int cur = CurrentControl(ctx, base, view, g_items.count);
      if (cur >= 0)
      {
        Invoke(ctx, base, view, Control(cur) + ".setState", {"Highlighted", 0});
      }
    }
  }

  // Up from the port's first item: the game's last highlighted again.
  // The first game item shown (the main menu's control 0 is a hidden one:
  // its video item is 1).
  int FirstGameItem(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    for (int i = 0; i < g_items.count; ++i)
    {
      if (IsTrue(Invoke(ctx, base, view, Control(i) + ".isVisible", {})) &&
          IsTrue(Invoke(ctx, base, view, Control(i) + ".isEnabled", {})))
      {
        return i;
      }
    }
    return 0;
  }

  // (`item`: the last game item up from the port's first, the first one
  // down from the port's last: the list goes round, as the screen's own.)
  void ItemsBackToGame(PPCContext &ctx, uint8_t *base, uint32_t view, int item)
  {
    ItemHighlight(ctx, base, view, -1);
    Invoke(ctx, base, view, Control(item) + ".setState", {"Highlighted", 1});
    SetNumber(ctx, base, view, kScreen + ".mCurrentSelection", item);
  }

  // Opens a page (`item`: the port's item it came from, -1 the game's video
  // item): the control settings screen, as the control item opens it.
  void ItemOpen(PPCContext &ctx, uint8_t *base, uint32_t view, int page, int item)
  {
    Debug("opening page " + std::to_string(page));
    PlaySound(ctx, base, view, SoundSelect());
    g_pending_page = page;
    g_return_item = item;
    if (g_pause)
    {
      Invoke(ctx, base, view, kScreen + ".goToScreen", {kPauseControlSettings.c_str()});
      return;
    }
    Invoke(ctx, base, view, kScreen + ".mMap.setValue", {"fromSettingsScreen", "true"});
    Invoke(ctx, base, view, kScreen + ".goToScreen", {kControlSettings.c_str(), 1});
  }

  void ItemsTick(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t view)
  {
    if (g_items.object != object)
    {
      int back = g_return_item;
      g_items = Items{};
      g_items.object = object;
      g_return_item = back;
    }
    if (g_items.source.empty())
    {
      if (g_items.tries >= 20 || int32_t(Now() - g_items.next_look) < 0)
      {
        return;
      }
      ++g_items.tries;
      g_items.next_look = Now() + 100;
      ItemsMake(ctx, base, view);
      if (!g_items.source.empty() && g_return_item >= 0)
      {
        // Back from its page. The screen is still coming in: the highlight
        // its script gives its first item may not be the current control
        // yet, so all its items' Highlighted states go off.
        ItemHighlight(ctx, base, view, g_return_item);
        for (int i = 0; i < g_items.count; ++i)
        {
          Invoke(ctx, base, view, Control(i) + ".setState", {"Highlighted", 0});
        }
      }
      if (!g_items.source.empty())
      {
        g_return_item = -1;
      }
      return;
    }
    ItemsFollow(ctx, base, view);
    // The screen (or the cursor) highlighted one of its own items.
    if (g_items.highlighted >= 0 && CurrentControl(ctx, base, view, g_items.count) >= 0)
    {
      Invoke(ctx, base, view, g_items.clips[g_items.highlighted] + g_items.inner + ".gotoAndPlay", {"Unhighlight"});
      g_items.highlighted = -1;
    }
  }

  // --- A page on the control settings screen --------------------------------

  // AO3Screens.F04_ControlSettings: six rows in mcSettings.buttons (0-2 a
  // name and a value: text_mc.text_txt / value_txt; 3-4 a name over a
  // segmented meter: optionsMeter_mc, its fill the width of mask_mc, 463
  // full; 5 the control scheme), the pad picture (mcController) and an arrow
  // pointing down at it. The port's rows are copies of row 0 (a toggle, a
  // choice) and row 3 (a slider), one under the other; the originals are
  // hidden. The copies live in mcSettings, so they come in and go with the
  // screen as its rows do.
  const std::string kButtons = "_level0.mcSettings.buttons";
  const std::string kTitleHolder = "_level0.resizableLeft_1";
  constexpr int kCopyDepth = 3400;
  constexpr double kMeterLeft = 47.35, kMeterSize = 463.0;
  // Steps down the list (the screen's own: rows 0-2 and the meters, as the
  // SWFs place them). The pause menu's (G08) list is higher, and its first
  // meter sits closer to the value rows.
  // `room`: how far below the first row's place the list may reach (the help
  // bar), `max_lift`: how much higher a longer list may start.
  struct RowLayout
  {
    double first_y, value_step, meter_step, value_to_meter, room, max_lift;
  };
  constexpr RowLayout kMainLayout{-17.45, 42.0, 73.0, 47.0, 1e9, 0.0};
  constexpr RowLayout kPauseLayout{-182.95, 40.6, 74.65, 27.1, 338.0, 90.0};
  // From a row's place down to its bottom (a meter's bar, a value row's text).
  constexpr double kMeterHeight = 50.0, kValueHeight = 30.0;
  constexpr double kValueWiden = 110.0;
  // G08's rows for the cursor, in a row's own space: where its text starts
  // (a value row's name, a meter's name over its bar) and how wide it is.
  constexpr double kPauseValueTop = 16.0, kPauseMeterTop = 24.0, kPauseRowLeft = 190.0, kPauseRowRight = 700.0;

  std::string Original(int i) { return kButtons + ".mMenuItem" + std::to_string(i) + "_mc"; }

  struct RowShown
  {
    std::string clip;
    std::string label, value; // as written
    double meter = -1.0;
    double y = 0.0;           // its place in the rows' clip
    bool highlighted = false;
  };

  struct PageState
  {
    uint32_t object = 0;
    int page = -1;
    bool ready = false;   // the rows are made
    bool dirty = false;
    bool leave_b = false; // the screen's last A / B was B: put the values back
    int focus = 0;        // the row selected
    int drag_row = -1;
    int edit_row = -1;
    std::string digits;
    std::bitset<256> held_keys;
    bool replace_digits = false;
    int tries = 0;
    uint32_t next_look = 0;
    std::vector<RowShown> rows;
    portsettings::Values saved_settings, saved_mapping;
    std::vector<double> saved; // the values when the screen came up
  } g_page;

  const Page &CurrentPage() { return Pages()[size_t(g_page.page)]; }
  bool PageActive(uint32_t object) { return g_page.object == object && g_page.page >= 0 && g_page.ready; }
  bool IsMeter(const Row &r) { return r.kind == Kind::kSlider; }

  // A row's name and value on the screen (in the game's encoding; a meter's
  // value goes after its name).
  void RowUpdate(PPCContext &ctx, uint8_t *base, uint32_t view, int i, bool force)
  {
    const Row &r = CurrentPage().rows[size_t(i)];
    RowShown &s = g_page.rows[size_t(i)];
    std::string label = Text(r.en, r.ru), value = ValueText(r);
    if (IsMeter(r))
    {
      label += g_page.edit_row == i ? "   [ " + g_page.digits + "_ ]" : "   [ " + value + " ]";
      value.clear();
    }
    auto put = [&](const std::string &path, const std::string &want, std::string &shown) {
      if (!force && shown == want)
      {
        return;
      }
      Value now = GetVariable(ctx, base, view, path);
      if (now.type == kTypeString && now.s != want)
      {
        SetString(ctx, base, view, path, want);
      }
      shown = want;
    };
    put(s.clip + ".text_mc.text_txt.text", label, s.label);
    if (!IsMeter(r))
    {
      put(s.clip + ".text_mc.value_txt.text", value, s.value);
    }
    else
    {
      double f = Fraction(r);
      if (force || std::fabs(f - s.meter) > 1e-6)
      {
        SetNumber(ctx, base, view, s.clip + ".optionsMeter_mc.mask_mc._width", std::max(0.1, f * kMeterSize));
        s.meter = f;
      }
    }
  }

  void RowHighlight(PPCContext &ctx, uint8_t *base, uint32_t view, int i, bool on)
  {
    RowShown &s = g_page.rows[size_t(i)];
    if (s.highlighted == on)
    {
      return;
    }
    s.highlighted = on;
    Invoke(ctx, base, view, s.clip + ".gotoAndPlay", {on ? "Highlight" : "Unhighlight"});
  }

  // The title: the screen's is a nameless text field in a clip that loops
  // (the red dot blinks, the text flickers) and places it anew, so it cannot
  // be written. That clip is hidden; the dot is drawn again and a field in
  // the same font says the page's name.
  //
  // The pause menu's (G08) is built as its items: a ">" and a text sprite on
  // the third depth, placed anew on a few frames of the loop; its text_txt is
  // written each poll (PageTitleFollow), the screen's look kept.
  void PageTitleFollow(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    // The text sprite's field has no name: it is the sprite's first depth.
    Value inst = Invoke(ctx, base, view, kTitleHolder + ".moveable.getInstanceAtDepth", {-16381});
    Value field = inst.type == kTypeString ? Invoke(ctx, base, view, inst.s + ".getInstanceAtDepth", {-16383}) : Value{};
    Value now = field.type == kTypeString ? GetVariable(ctx, base, view, field.s + ".text") : Value{};
    const Page &p = CurrentPage();
    std::string want = Text(p.title_en, p.title_ru);
    if (now.type == kTypeString && now.s != want)
    {
      SetString(ctx, base, view, field.s + ".text", want);
    }
  }

  void PageTitle(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    if (g_pause)
    {
      PageTitleFollow(ctx, base, view);
      return;
    }
    SetBool(ctx, base, view, kTitleHolder + ".moveable._visible", false);
    const std::string dot = kTitleHolder + ".portTitleDot";
    Invoke(ctx, base, view, kTitleHolder + ".createEmptyMovieClip", {"portTitleDot", 3200});
    Invoke(ctx, base, view, dot + ".beginFill", {0xE01010, 100});
    constexpr double kPi = 3.14159265358979323846, kR = 70.0;
    Invoke(ctx, base, view, dot + ".moveTo", {int32_t(kR), 0});
    for (int k = 0; k < 8; ++k)
    {
      double a0 = k * kPi / 4.0, a1 = (k + 1) * kPi / 4.0, am = (a0 + a1) / 2.0, rc = kR / std::cos(kPi / 8.0);
      Invoke(ctx, base, view, dot + ".curveTo",
             {int32_t(std::lround(rc * std::cos(am))), int32_t(std::lround(rc * std::sin(am))),
              int32_t(std::lround(kR * std::cos(a1))), int32_t(std::lround(kR * std::sin(a1)))});
    }
    Invoke(ctx, base, view, dot + ".endFill", {});
    SetNumber(ctx, base, view, dot + "._x", 26.2);
    SetNumber(ctx, base, view, dot + "._y", 43.0);
    SetNumber(ctx, base, view, dot + "._xscale", 10.5);
    SetNumber(ctx, base, view, dot + "._yscale", 10.5);
    const Page &p = CurrentPage();
    MakeField(ctx, base, view, kTitleHolder, "portTitle", 3201, 44, 22, 700, 70, 38, 0xFFFFFF, "left",
              Utf8(p.title_en, p.title_ru));
  }

  void PageMake(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    const Page &p = CurrentPage();
    // The screen's own: rows, pad picture and its arrow out of sight (and
    // of the cursor's hitTest).
    SetBool(ctx, base, view, "_level0.mcController._visible", false);
    // F04's arrow is in the rows' clip; G08's (a square turned 45 degrees)
    // in mcSettings, under them.
    Value arrow = g_pause ? Invoke(ctx, base, view, "_level0.mcSettings.getInstanceAtDepth", {-16381})
                          : Invoke(ctx, base, view, kButtons + ".getInstanceAtDepth", {-16310});
    if (arrow.type == kTypeString)
    {
      SetBool(ctx, base, view, arrow.s + "._visible", false);
    }
    PageTitle(ctx, base, view);

    g_page.rows.assign(p.rows.size(), RowShown{});
    const RowLayout &lay = g_pause ? kPauseLayout : kMainLayout;
    auto step = [&](size_t i) {
      bool to_meter = i + 1 < p.rows.size() && IsMeter(p.rows[i + 1]) && !IsMeter(p.rows[i]);
      return IsMeter(p.rows[i]) ? lay.meter_step : to_meter ? lay.value_to_meter : lay.value_step;
    };
    // A long page that would reach the help bar starts higher (into the
    // empty band under the title).
    double extent = 0.0;
    for (size_t i = 0; i + 1 < p.rows.size(); ++i)
    {
      extent += step(i);
    }
    extent += p.rows.empty() ? 0.0 : IsMeter(p.rows.back()) ? kMeterHeight : kValueHeight;
    double y = lay.first_y - std::clamp(extent - lay.room, 0.0, lay.max_lift);
    for (size_t i = 0; i < p.rows.size(); ++i)
    {
      const Row &r = p.rows[i];
      RowShown &s = g_page.rows[i];
      int source = IsMeter(r) ? 3 : 0;
      std::string name = "portRow" + std::to_string(i);
      Invoke(ctx, base, view, Original(source) + ".duplicateMovieClip", {name.c_str(), kCopyDepth + int(i)});
      s.clip = kButtons + "." + name;
      SetNumber(ctx, base, view, s.clip + "._x", Number(ctx, base, view, Original(source) + "._x", 0.0));
      SetNumber(ctx, base, view, s.clip + "._y", y);
      s.y = y;
      SetBool(ctx, base, view, s.clip + "._visible", true);
      Invoke(ctx, base, view, s.clip + ".gotoAndStop", {"normal"});
      if (!IsMeter(r))
      {
        // The value field is the screen's, made for "ON" / "OFF": 87 wide,
        // right-aligned. Wider to the left for ПОДРОБНО / ОБЫЧНОЕ (its right
        // edge stays; the long values stand by short names).
        const std::string v = s.clip + ".text_mc.value_txt";
        SetNumber(ctx, base, view, v + "._x", Number(ctx, base, view, v + "._x", 575.9) - kValueWiden);
        SetNumber(ctx, base, view, v + "._width", Number(ctx, base, view, v + "._width", 87.0) + kValueWiden);
      }
      y += step(i); // a meter row after a value row: placed as the screen's first meter
      RowUpdate(ctx, base, view, int(i), true);
    }
    // The screen's rows, once copied (a copy takes its source's properties):
    // a row's TeaControl sets its clip's _visible from its Visible state
    // again and again, so hidden through the control, and moved off the
    // screen.
    for (int i = 0; i < 6; ++i)
    {
      InvokeN(ctx, base, view, Control(i) + ".setVisible", {0});
      SetBool(ctx, base, view, Original(i) + "._visible", false);
      SetNumber(ctx, base, view, Original(i) + "._x", -4000.0);
    }
    g_page.focus = 0;
    RowHighlight(ctx, base, view, 0, true);

    g_page.saved_settings = PageValues(g_page.page);
    if (g_page.page == kGameplay)
      g_page.saved_mapping = PageValues(kGameplay, true);
    g_page.saved.clear();
    for (const Row &r : p.rows)
    {
      g_page.saved.push_back(r.get());
    }
    g_presses.prev = 0xFFFF; // nothing held over from the options screen counts as pressed
    g_presses.edges = 0;
    g_page.ready = true;
    Debug("page " + std::to_string(g_page.page) + " made");
  }

  // The screen left: its values kept and saved, or put back (its B).
  void PageFinish()
  {
    if (g_page.page < 0)
    {
      return;
    }
    if (g_page.leave_b && g_page.ready)
    {
      const Page &p = CurrentPage();
      for (size_t i = 0; i < p.rows.size() && i < g_page.saved.size(); ++i)
      {
        if (std::fabs(p.rows[i].get() - g_page.saved[i]) > 1e-9)
        {
          p.rows[i].set(g_page.saved[i]);
        }
      }
      Debug("page " + std::to_string(g_page.page) + " discarded");
    }
    else if (g_page.dirty)
    {
      const char *file = (g_page.page == kSound || g_page.page == kGameplay) ? "audio.toml" : g_page.page == kMouse ? "mapping.toml" : "graphics.toml";
      if (!portsettings::SaveChanges(file, g_page.saved_settings, PageValues(g_page.page)))
        Debug(std::string("could not save ") + file);
      if (g_page.page == kGameplay &&
          !portsettings::SaveChanges("mapping.toml", g_page.saved_mapping, PageValues(kGameplay, true)))
        Debug("could not save mapping.toml");
    }
    g_page = PageState{};
  }

  void PageTick(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t view, bool left_held)
  {
    if (g_page.object != object)
    {
      PageFinish();
      g_page.object = object;
      g_page.page = g_pending_page;
      g_pending_page = -1;
    }
    if (g_page.page < 0)
    {
      return; // the game's own control settings
    }
    uint32_t t = Now();
    if (!g_page.ready)
    {
      // As soon as the screen's script has set it up (initScrolls ran).
      if (g_page.tries >= 100 || int32_t(t - g_page.next_look) < 0)
      {
        return;
      }
      ++g_page.tries;
      g_page.next_look = t + 20;
      if (GetVariable(ctx, base, view, kScreen + ".mScroll2").type == kTypeUndefined)
      {
        return;
      }
      PageMake(ctx, base, view);
      return;
    }
    const Page &p = CurrentPage();
    if (g_page.edit_row >= 0)
    {
      DWORD process = 0;
      GetWindowThreadProcessId(GetForegroundWindow(), &process);
      if (process != GetCurrentProcessId())
        g_page.edit_row = -1;
      else
      {
        auto pressed = [](int key) {
          bool down = ao2::menu::KeyHeld(key);
          bool edge = down && !g_page.held_keys[key];
          g_page.held_keys[key] = down;
          return edge;
        };
        auto append = [](char ch) {
          if (g_page.replace_digits) g_page.digits.clear();
          g_page.replace_digits = false;
          if (g_page.digits.size() < 12 && (ch != '.' || g_page.digits.find('.') == std::string::npos))
            g_page.digits.push_back(ch);
        };
        for (int i = 0; i < 10; ++i)
          if (pressed('0' + i) | pressed(VK_NUMPAD0 + i)) append(char('0' + i));
        if (pressed(VK_DECIMAL) | pressed(VK_OEM_PERIOD) | pressed(VK_OEM_COMMA)) append('.');
        if (pressed(VK_BACK))
        {
          if (g_page.replace_digits) g_page.digits.clear();
          else if (!g_page.digits.empty()) g_page.digits.pop_back();
          g_page.replace_digits = false;
        }
        if (pressed(VK_RETURN))
        {
          const Row &r = p.rows[size_t(g_page.edit_row)];
          double number = 0;
          const char *end = g_page.digits.data() + g_page.digits.size();
          auto parsed = std::from_chars(g_page.digits.data(), end, number);
          if (parsed.ec == std::errc{} && parsed.ptr == end)
          {
            double v = std::clamp(number / (r.percent ? 100.0 : 1.0), r.lo, r.hi);
            double before = r.get();
            r.set(r.whole ? std::round(v) : v);
            g_page.dirty |= r.get() != before;
          }
          g_page.edit_row = -1;
        }
        if (pressed(VK_ESCAPE)) g_page.edit_row = -1;
      }
    }
    // A drag on a meter.
    if (g_page.drag_row >= 0)
    {
      if (!left_held)
      {
        g_page.drag_row = -1;
      }
      else
      {
        const Row &r = p.rows[size_t(g_page.drag_row)];
        double x = Number(ctx, base, view, g_page.rows[size_t(g_page.drag_row)].clip + ".optionsMeter_mc._xmouse",
                          kMeterLeft);
        double before = r.get();
        SetFraction(r, (x - kMeterLeft) / kMeterSize);
        g_page.dirty = g_page.dirty || r.get() != before;
      }
    }
    bool look = int32_t(t - g_page.next_look) >= 0;
    if (look)
    {
      g_page.next_look = t + 500;
    }
    // The screen's rows stay hidden (every poll: their controls may show
    // them again).
    for (int i = 0; i < 6; ++i)
    {
      if (IsTrue(GetVariable(ctx, base, view, Original(i) + "._visible")))
      {
        SetBool(ctx, base, view, Original(i) + "._visible", false);
        SetNumber(ctx, base, view, Original(i) + "._x", -4000.0);
      }
    }
    for (size_t i = 0; i < p.rows.size(); ++i)
    {
      RowUpdate(ctx, base, view, int(i), look);
    }
    if (g_pause)
    {
      PageTitleFollow(ctx, base, view);
    }
  }

  void PageFocus(PPCContext &ctx, uint8_t *base, uint32_t view, int row)
  {
    if (row == g_page.focus)
    {
      return;
    }
    RowHighlight(ctx, base, view, g_page.focus, false);
    g_page.focus = row;
    RowHighlight(ctx, base, view, row, true);
  }

  void PageChange(PPCContext &ctx, uint8_t *base, uint32_t view, int row, int dir, bool wrap)
  {
    const Row &r = CurrentPage().rows[size_t(row)];
    double before = r.get();
    Step(r, dir, wrap);
    if (r.get() == before)
    {
      return;
    }
    g_page.dirty = true;
    PlaySound(ctx, base, view, SoundValue());
    RowUpdate(ctx, base, view, row, false);
  }

  // The current poll's top menu.
  uint32_t g_object = 0, g_view = 0;
  std::string g_name;
  bool g_b_held = false;
  uint16_t g_strip_held = 0; // presses kept from the screen until released

  // The main menu's options items (F03) under the cursor, by their text. An
  // item (mMenuItemN_mc) is turned ~20° and scaled 1.15; its label sprite (on
  // its first depth, 15 down) holds a left-aligned field 650-735 wide and 73
  // high (52 px font), and its highlight is a band of scan lines far wider
  // still: the items' shapes reach over their neighbours and far past their
  // words. An item is the text's own width (and a margin), and across the
  // list the band halfway to the next item's text (in the label's turned
  // space, where the items lie one under another). The game's item index, or
  // kPortItemBase + the port's, or -1.
  constexpr int kPortItemBase = 1000;
  constexpr double kTextLeftMargin = 10.0, kTextRightMargin = 16.0; // label units (~1.15 px)
  int MainOptionsItemAt(PPCContext &ctx, uint8_t *base, uint32_t view)
  {
    struct Label
    {
      int id;
      double mx, my;   // the cursor in the label's space
      double width;    // its text's
      double center;   // its text's middle, down
    };
    Label labels[16 + kItemCount];
    int count = 0;
    auto add = [&](int id, const std::string &item) {
      Value inst = Invoke(ctx, base, view, item + ".getInstanceAtDepth", {-16383});
      if (inst.type != kTypeString || count >= int(std::size(labels)))
      {
        return;
      }
      Value w = GetVariable(ctx, base, view, inst.s + ".text_txt.textWidth");
      Value h = GetVariable(ctx, base, view, inst.s + ".text_txt.textHeight");
      Value fy = GetVariable(ctx, base, view, inst.s + ".text_txt._y");
      Value mx = GetVariable(ctx, base, view, inst.s + "._xmouse");
      Value my = GetVariable(ctx, base, view, inst.s + "._ymouse");
      if (w.type != kTypeNumber || h.type != kTypeNumber || mx.type != kTypeNumber || my.type != kTypeNumber ||
          w.n <= 0.0)
      {
        return;
      }
      // The field's gutter is 2 on each side.
      labels[count++] = {id, mx.n, my.n, w.n, (fy.type == kTypeNumber ? fy.n : 2.0) + 2.0 + h.n / 2.0};
    };
    int n = std::clamp(int(Number(ctx, base, view, kGroup + ".mControls.length", 0.0)), 0, 16);
    for (int i = 0; i < n; ++i)
    {
      if (!IsTrue(Invoke(ctx, base, view, Control(i) + ".isVisible", {})) ||
          !IsTrue(Invoke(ctx, base, view, Control(i) + ".isEnabled", {})))
      {
        continue;
      }
      Value t = GetVariable(ctx, base, view, Control(i) + ".mView.mClip._target");
      if (t.type == kTypeString)
      {
        add(i, LevelPath(t.s));
      }
    }
    for (int k = 0; k < kItemCount; ++k)
    {
      add(kPortItemBase + k, g_items.clips[k]);
    }
    if (count == 0)
    {
      return -1;
    }
    // The step from one item to the next in the label's space: the same
    // cursor is that much higher in the next item's.
    double step = 0.0;
    for (int i = 0; i + 1 < count; ++i)
    {
      double d = std::fabs(labels[i].my - labels[i + 1].my);
      step = step == 0.0 || (d > 1.0 && d < step) ? d : step;
    }
    int best = -1;
    double best_off = 1e9;
    for (int i = 0; i < count; ++i)
    {
      const Label &l = labels[i];
      double half = step > 1.0 ? step / 2.0 : 30.0;
      double off = std::fabs(l.my - l.center);
      if (l.mx >= 2.0 - kTextLeftMargin && l.mx <= 4.0 + l.width + kTextRightMargin && off <= half && off < best_off)
      {
        best = l.id;
        best_off = off;
      }
    }
    return best;
  }
} // namespace

namespace ao2::menusettings
{
  void Tick(PPCContext &ctx, uint8_t *base, uint32_t object, uint32_t view, const std::string &name, bool left_held)
  {
    if (!REXCVAR_GET(ao2_options_pages))
    {
      object = 0;
    }
    g_object = object;
    g_view = view;
    g_name = object ? name : std::string();
    g_pause = g_name.rfind("AO3InGameScreens.", 0) == 0;
    if (object && IsOptions(name))
    {
      ItemsTick(ctx, base, object, view);
    }
    if (object && IsControlSettings(name))
    {
      PageTick(ctx, base, object, view, left_held);
    }
    else if (g_page.object &&
             (!object || name.rfind("AO3Screens.F", 0) == 0 || name.rfind("AO3InGameScreens.G", 0) == 0))
    {
      // Another screen (or none): the page was left. A popup over it is not
      // a screen.
      PageFinish();
    }
  }

  int OptionsItemAt(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &group, int32_t x, int32_t y)
  {
    if (!g_object || view != g_view || g_pause || !IsOptions(g_name) || g_items.source.empty() || group != kGroup)
    {
      return kNotOptionsItems;
    }
    return MainOptionsItemAt(ctx, base, view);
  }

  bool Mouse(PPCContext &ctx, uint8_t *base, uint32_t view, int32_t x, int32_t y, bool click)
  {
    if (!g_object || view != g_view)
    {
      return false;
    }
    // The main menu's items: by their text (MainOptionsItemAt), the game's
    // as well (menu_mouse.cpp asks OptionsItemAt).
    if (IsOptions(g_name) && !g_items.source.empty() && !g_pause)
    {
      int at = MainOptionsItemAt(ctx, base, view);
      int k = at - kPortItemBase;
      if (k < 0 || k >= kItemCount)
      {
        return false;
      }
      if (g_items.highlighted != k)
      {
        PlaySound(ctx, base, view, SoundItem());
      }
      ItemHighlight(ctx, base, view, k);
      if (click)
      {
        ItemOpen(ctx, base, view, ItemPage(k), k);
      }
      return true;
    }
    // Where two items' (or rows') shapes overlap, the lower one wins, as
    // for the game's items (menu_mouse.cpp GroupItemAt): looked at from the
    // bottom up.
    if (IsOptions(g_name) && !g_items.source.empty())
    {
      for (int k = kItemCount - 1; k >= 0; --k)
      {
        if (HitTest(ctx, base, view, g_items.clips[k], x, y))
        {
          if (g_items.highlighted != k)
          {
            PlaySound(ctx, base, view, SoundItem());
          }
          ItemHighlight(ctx, base, view, k);
          if (click)
          {
            ItemOpen(ctx, base, view, ItemPage(k), k);
          }
          return true;
        }
      }
      return false;
    }
    if (IsControlSettings(g_name) && PageActive(g_object))
    {
      for (size_t i = g_page.rows.size(); i-- > 0;)
      {
        const RowShown &s = g_page.rows[i];
        // G08's rows have no backing shape out of their highlight (its
        // flicker sprite), a text's shape is not hit and its fields' boxes
        // reach well below the text: there a row is the band from its text's
        // top down to the next row's (the cursor in the row's own space).
        bool hit = false;
        if (!g_pause)
        {
          hit = HitTest(ctx, base, view, s.clip, x, y);
        }
        else
        {
          bool meter = IsMeter(CurrentPage().rows[i]);
          double top = meter ? kPauseMeterTop : kPauseValueTop;
          double height = i + 1 < g_page.rows.size() ? g_page.rows[i + 1].y - s.y - top +
                                                           (IsMeter(CurrentPage().rows[i + 1]) ? kPauseMeterTop
                                                                                               : kPauseValueTop)
                                                     : (meter ? kPauseLayout.meter_step : kPauseLayout.value_step);
          double mx = Number(ctx, base, view, s.clip + "._xmouse", -1e9);
          double my = Number(ctx, base, view, s.clip + "._ymouse", -1e9);
          hit = mx >= kPauseRowLeft && mx <= kPauseRowRight && my >= top && my < top + height;
        }
        if (!hit)
        {
          continue;
        }
        int row = int(i);
        if (g_page.focus != row)
        {
          PlaySound(ctx, base, view, SoundRow());
          PageFocus(ctx, base, view, row);
        }
        if (click)
        {
          g_page.edit_row = -1;
          const Row &r = CurrentPage().rows[i];
          if (IsMeter(r))
          {
            const std::string label = s.clip + ".text_mc.text_txt";
            double my = Number(ctx, base, view, s.clip + ".text_mc._ymouse", -1) -
                        Number(ctx, base, view, label + "._y", 0);
            double height = Number(ctx, base, view, label + ".textHeight", 0);
            if (my >= 0 && my <= height + 2)
            {
              g_page.edit_row = row;
              g_page.drag_row = -1;
              g_page.digits = ValueText(r);
              if (g_page.digits.ends_with('%')) g_page.digits.pop_back();
              g_page.replace_digits = true;
              g_page.held_keys.reset();
              return true;
            }
            double mx = Number(ctx, base, view, s.clip + ".optionsMeter_mc._xmouse", kMeterLeft);
            if (mx < kMeterLeft - 8.0 || mx > kMeterLeft + kMeterSize + 8.0)
            {
              PageChange(ctx, base, view, row, mx < kMeterLeft ? -1 : 1, false); // beside the meter
            }
            else
            {
              double before = r.get();
              SetFraction(r, (mx - kMeterLeft) / kMeterSize);
              g_page.dirty = g_page.dirty || r.get() != before;
              g_page.drag_row = row;
              PlaySound(ctx, base, view, SoundValue());
            }
          }
          else
          {
            PageChange(ctx, base, view, row, 1, true);
          }
        }
        return true;
      }
    }
    return false;
  }

  void FilterPad(PPCContext &ctx, uint8_t *base, uint32_t state)
  {
    uint8_t *p = base + state;
    uint16_t buttons = uint16_t(p[4] << 8 | p[5]);
    static uint16_t editing_buttons = 0;
    editing_buttons &= buttons;
    if (PageActive(g_object) && (g_page.edit_row >= 0 || ((g_page.held_keys[VK_RETURN] || g_page.held_keys[VK_ESCAPE]) && (buttons & (kA | kB)))))
      editing_buttons |= buttons & (kA | kB);
    buttons &= ~editing_buttons;
    p[4] = uint8_t(buttons >> 8);
    p[5] = uint8_t(buttons);
    if (g_page.edit_row < 0) g_page.held_keys.reset();
    int16_t lx = LoadS16(p + 8), ly = LoadS16(p + 10);
    uint16_t dirs = uint16_t((buttons & (kUp | kDown | kLeft | kRight)) | (ly > kStickDeadzone ? kUp : 0) |
                             (ly < -kStickDeadzone ? kDown : 0) | (lx < -kStickDeadzone ? kLeft : 0) |
                             (lx > kStickDeadzone ? kRight : 0));
    uint16_t pressed = g_presses.Update(uint16_t(dirs | (buttons & kA)));
    bool b_edge = (buttons & kB) && !g_b_held;
    g_b_held = (buttons & kB) != 0;
    uint16_t held = uint16_t(dirs | (buttons & kA));
    g_strip_held = uint16_t(g_strip_held & held);
    if (!g_object)
    {
      return;
    }
    uint32_t view = g_view;
    uint16_t strip = 0;
    bool stick = false;

    if (IsOptions(g_name) && !g_items.source.empty())
    {
      // Up / down are the port's on this screen, over the game's items too
      // (its group stepped with its own highlightPrevious/NextControl): one
      // list that goes round, and a held direction keeps stepping across
      // the game's items and the port's (handed over to the screen, a held
      // press stopped at the first port item, being kept from it).
      int k = g_items.highlighted;
      if (pressed & (kUp | kDown))
      {
        bool up = (pressed & kUp) != 0;
        PlaySound(ctx, base, view, SoundItem());
        if (k >= 0)
        {
          if (up)
          {
            k == 0 ? ItemsBackToGame(ctx, base, view, g_items.count - 1) : ItemHighlight(ctx, base, view, k - 1);
          }
          else
          {
            k + 1 < kItemCount ? ItemHighlight(ctx, base, view, k + 1)
                               : ItemsBackToGame(ctx, base, view, FirstGameItem(ctx, base, view));
          }
        }
        else
        {
          int cur = CurrentControl(ctx, base, view, g_items.count);
          int first = FirstGameItem(ctx, base, view);
          if (cur < 0)
          {
            ItemsBackToGame(ctx, base, view, up ? g_items.count - 1 : first);
          }
          else if (up ? cur == first : cur == g_items.count - 1)
          {
            ItemHighlight(ctx, base, view, up ? kItemCount - 1 : 0);
          }
          else
          {
            Invoke(ctx, base, view, kGroup + (up ? ".highlightPreviousControl" : ".highlightNextControl"), {});
            int now = CurrentControl(ctx, base, view, g_items.count);
            if (now >= 0)
            {
              SetNumber(ctx, base, view, kScreen + ".mCurrentSelection", now);
            }
          }
        }
      }
      strip = kUp | kDown;
      stick = true;
      if (k >= 0)
      {
        if (pressed & kA)
        {
          ItemOpen(ctx, base, view, ItemPage(k), k);
        }
        strip |= kA;
      }
      else if ((buttons & kA) && CurrentControl(ctx, base, view, g_items.count) == VideoItem())
      {
        // The game's video item: the graphics page instead of the
        // brightness calibration.
        if (pressed & kA)
        {
          ItemOpen(ctx, base, view, kGraphics, -1);
        }
        strip |= kA;
      }
    }
    else if (IsControlSettings(g_name) && PageActive(g_object))
    {
      int rows = int(g_page.rows.size());
      int row = g_page.focus;
      // The screen's A and B stay its own (A saves its own settings as they
      // were); which one came last decides whether the rows keep their
      // values when it goes.
      if (pressed & kA)
      {
        g_page.leave_b = false;
      }
      if (b_edge)
      {
        g_page.leave_b = true;
      }
      if ((pressed & kUp) && row > 0)
      {
        PlaySound(ctx, base, view, SoundRow());
        PageFocus(ctx, base, view, row - 1);
      }
      else if ((pressed & kDown) && row + 1 < rows)
      {
        PlaySound(ctx, base, view, SoundRow());
        PageFocus(ctx, base, view, row + 1);
      }
      else if ((pressed & (kLeft | kRight)) && row >= 0)
      {
        const Row &r = CurrentPage().rows[size_t(row)];
        // A toggle or a choice does not repeat while held.
        if (r.kind == Kind::kSlider || (g_presses.edges & (kLeft | kRight)))
        {
          PageChange(ctx, base, view, row, (pressed & kLeft) ? -1 : 1, r.kind == Kind::kToggle);
        }
      }
      // Up / down / left / right never reach the screen's script (they would
      // move its hidden rows and change its own settings).
      strip = kUp | kDown | kLeft | kRight;
      stick = true;
    }
    // A press the port took stays from the screen until let go: the pad is
    // polled more often than the screen's script runs, and a press that
    // handed the highlight back (up from the port's first item) would
    // otherwise reach the screen on the next poll as a press of its own.
    strip = uint16_t(strip | g_strip_held);
    stick = stick || (g_strip_held & dirs) != 0;
    g_strip_held = uint16_t(g_strip_held | (strip & held));
    if (strip)
    {
      buttons = uint16_t(buttons & ~strip);
      p[4] = uint8_t(buttons >> 8);
      p[5] = uint8_t(buttons);
    }
    if (stick)
    {
      std::memset(p + 8, 0, 4);
    }
  }
} // namespace ao2::menusettings

namespace
{
  // MP TU3 GFxMovieRoot constructor sub_8297B488. Never dispatch through
  // a campaign vtable or a stale movie player during a screen transition.
  struct MovieState
  {
    uint32_t masks = 0;
    uint32_t lobby = 0;
    uint32_t frontend = 0, ingame = 0, pauseView = 0;
    uint32_t optionsView = 0, optionsFlags = 0, dialogView = 0;
    bool pause = false;
    bool operator==(const MovieState &) const = default;
  };

  MovieState PlayingMovies(uint8_t *base)
  {
    using namespace ao2::ue3;
    using ao2::guest::LoadU32;
    // The frontend and pause players coexist. Cache movie objects, never
    // the selected player or its view. An inactive movie can start at any poll.
    static std::vector<uint32_t> movies;
    static uint64_t nextScan = 0;
    static uint32_t cls = 0;
    const auto now = GetTickCount64();
    if (now >= nextScan)
    {
      nextScan = now + 1000;
      movies.clear();
      cls = FindClass(base, "GFxMovie");
      if (!cls) return {};
      ScanScope scan;
      for (uint32_t i = 0, n = ObjectCount(base); i < n; ++i)
      {
        auto obj = ObjectAt(base, i);
        if (obj && IsLive(base, obj) && LoadU32(base, obj + 52) == cls)
          movies.push_back(obj);
      }
    }
    MovieState state;
    ScanScope scan;
    for (auto object : movies)
    {
      if (!IsLive(base, object) || !IsReadableRange(base, object, 72) ||
          LoadU32(base, object + 52) != cls) continue;
      uint32_t player = LoadU32(base, object + 68);
      if (!player || !IsReadableRange(base, player, 56)) continue;
      uint32_t path = LoadU32(base, player), length = LoadU32(base, player + 4);
      if (!length || length > 128 || !IsReadableRange(base, path, length)) continue;
      std::string_view name(reinterpret_cast<const char *>(base + path), length - 1);
      uint32_t view = LoadU32(base, player + 52);
      if (!view || !IsReadableRange(base, view, 40) || LoadU32(base, view) != 0x82080D30) continue;
      if (name.ends_with("/Ao3Frontend")) state.lobby = view;
      else if (name.ends_with("/Ao3CharacterSelection")) state.masks = view;
      else if (name.ends_with("/Ao3OptionsIngame")) state.ingame = view;
      // TU3 match movies have flags 0x02140000 even while displayed.
      // Frontend Options can also render with 0x02140000. Keep the
      // unflagged candidate for verification against the rendered list.
      else if (name.ends_with("/Ao3Options"))
      {
        const auto flags = LoadU32(base, player + 40);
        if (flags & 0x1000) state.frontend = view;
        if (!state.frontend || state.frontend == view)
        {
          state.optionsView = view;
          state.optionsFlags = flags;
        }
      }
      else if (name.ends_with("/Ao3Pause")) state.pauseView = view;
      else if (name.ends_with("/Ao3QuitVerification") ||
               name.ends_with("/Ao3OptionsControl") || name.ends_with("/Ao3ErrorDialog"))
      {
        state.pause = true;
        state.dialogView = view;
      }
    }
    return state;
  }

  const auto &VersusPages()
  {
    static const auto pages = [] {
      auto result = Pages();
      auto flag = [](const char *key, const char *en, const char *ru) {
        return Toggle(en, ru, "", "", [key] { return rex::cvar::Query<bool>(key); },
                      [key](bool on) { rex::cvar::SetFlagByName(key, on ? "true" : "false"); });
      };
      result[kEffects].rows.push_back(flag("ao2_ambient_occlusion_half", "HALF RESOLUTION SSAO", "SSAO В ПОЛОВИННОМ РАЗРЕШЕНИИ"));
      auto &rows = result[kMouse].rows;
      rows.push_back(flag("ao2_walk_toggle", "TOGGLE WALK", "ХОДЬБА ПО НАЖАТИЮ"));
      rows.push_back(Slider("WALK SPEED", "СКОРОСТЬ ХОДЬБЫ", "", "",
          [] { return rex::cvar::Query<double>("ao2_walk_speed"); },
          [](double v) { rex::cvar::SetFlagByName("ao2_walk_speed", Num(v)); }, .1, 1, .05));
      rows.push_back(flag("ao2_keyboard_circle", "NORMALIZE DIAGONALS", "ОДИНАКОВАЯ СКОРОСТЬ ПО ДИАГОНАЛИ"));
      rows.push_back(flag("ao2_menu_keys", "SEPARATE MENU KEYS", "ОТДЕЛЬНЫЕ КЛАВИШИ МЕНЮ"));
      return result;
    }();
    return pages;
  }

  portsettings::Values VersusValues(int page)
  {
    auto values = PageValues(page);
    if (page == kGameplay)
      for (auto &entry : PageValues(page, true)) values.push_back(entry);
    if (page == kSound) values.emplace_back("audio_mute", "false");
    if (page == kMouse)
      for (auto key : {"ao2_walk_toggle", "ao2_walk_speed", "ao2_keyboard_circle", "ao2_menu_keys"})
        values.emplace_back(key, rex::cvar::GetFlagByName(key));
    if (page == kEffects)
      values.emplace_back("ao2_ambient_occlusion_half", rex::cvar::GetFlagByName("ao2_ambient_occlusion_half"));
    return values;
  }

  void ApplyVersus(PPCContext &ctx, uint8_t *base, int page)
  {
    if (page == kDisplay)
    {
      ao2::gpu::RendererSetResolutionScale(REXCVAR_GET(ao2_native_gpu_resolution_scale));
      ao2::perf::SetMode(REXCVAR_GET(ao2_fps_overlay));
    }
    if (page == kGameplay)
      rex::cvar::SetFlagByName("mnk_mouse_to_stick", REXCVAR_GET(ao2_mouse_aim) ? "false" : "true");
    if (page == kSound) ao2::audio::GameThreadTick(ctx, base);
  }

  struct VersusOptions
  {
    uint32_t view = 0;
    int page = -1, row = 0;
    bool settings = false, failed = false;
    int first = 0;
    int video = 0, target = -1, previous = -1;
    int stepFrom = 0, scrollSteps = 0;
    bool releaseStep = false;
    double top[7]{};
    bool confirm = false;
    uint64_t nextMove = 0, expires = 0, checkLayout = 0;
    Presses keys;
    std::vector<double> saved;
    void Restore(PPCContext &ctx, uint8_t *base)
    {
      if (page < 0) return;
      const auto &rows = VersusPages()[page].rows;
      for (size_t i = 0; i < saved.size(); ++i)
        if (rows[i].get() != saved[i]) rows[i].set(saved[i]);
      ApplyVersus(ctx, base, page);
    }
  };

  // The seven printed rows on Ao3OptionsIngame span y=216..528.
  constexpr int kListTop = 216, kVisibleRows = 7;
  constexpr int kScrollX = 1045, kScrollUpY = 238, kScrollDownY = 506;
  int RowTop(int i) { return kListTop + (i * 312 + 3) / kVisibleRows; }

  void ShowNativeOptions(PPCContext &ctx, uint8_t *base, uint32_t view, bool show)
  {
    // Preserve the actual help bar, localized title and background artwork.
    for (auto name : {"Selector", "Setup_Option1", "Setup_Option2", "Setup_Option3",
                      "Setup_Option4", "Setup_Option5", "Setup_Option6"})
      SetBool(ctx, base, view, std::string("_root.") + name + "._visible", show);
  }
  const std::string mpList = "_root.portOptions";

  bool DrawVersus(PPCContext &ctx, uint8_t *base, const VersusOptions &s)
  {
    auto view = s.view;
    Invoke(ctx, base, view, mpList + ".removeMovieClip", {});
    Invoke(ctx, base, view, "_root.createEmptyMovieClip", {"portOptions", 3100});
    const auto &pages = VersusPages();
    const Page *page = s.page < 0 ? nullptr : &pages[s.page];
    const int count = page ? int(page->rows.size()) : kPageCount;
    constexpr int yellow = 0xFFCC00;
    auto field = [&](int id, int x, int y, int width, int size, const std::string &text,
                     bool selected, const char *align = "left", const char *font = "$Submit") {
      auto path = MakeField(ctx, base, view, mpList, "line" + std::to_string(id),
                            3200 + id, x, y, width, 45, size, yellow, align, text, false, font);
      if (!selected) SetNumber(ctx, base, view, path + "._alpha", 65);
    };
    for (int i = 0; i < kVisibleRows && s.first + i < count; ++i)
    {
      const int index = s.first + i, y = RowTop(i);
      const bool current = index == s.row;
      if (current) field(50, 237, y + 2, 32, 34, ">", true, "center", "$UnitedSans");
      if (page)
      {
        const Row &r = page->rows[index];
        field(i + 1, 299, y + 5, 457, 25, Utf8(r.en, r.ru), current, "left", "$UnitedSans");
        field(i + 30, 753, y + 5, 236, 25, ValueText(r), current, "center", "$UnitedSans");
        if (current)
        {
          field(51, 731, y + 4, 25, 26, "<", true, "center", "$UnitedSans");
          field(52, 982, y + 4, 25, 26, ">", true, "center", "$UnitedSans");
        }
      }
      else
        field(i + 1, 299, y, 695, 35, index == kGraphics ? Utf8("VIDEO", "ВИДЕО") :
              Utf8(pages[index].item_en, pages[index].item_ru), current);
    }
    if (Number(ctx, base, view, mpList + ".line1._width") <= 0) return false;
    if (page)
      field(60, 565, 149, 440, 26, s.failed ? Utf8("SAVE FAILED", "ОШИБКА ЗАПИСИ") :
            Utf8(page->title_en, page->title_ru), true, "right", "$UnitedSans");
    // Draw the chevrons in the margin, outside the value hit boxes.
    // The embedded fonts do not need to contain arrow glyphs.
    auto arrow = [&](int y, int dy) {
      Invoke(ctx, base, view, mpList + ".beginFill", {yellow, 100});
      Invoke(ctx, base, view, mpList + ".moveTo", {kScrollX - 11, y - dy * 6});
      Invoke(ctx, base, view, mpList + ".lineTo", {kScrollX, y + dy * 5});
      Invoke(ctx, base, view, mpList + ".lineTo", {kScrollX + 11, y - dy * 6});
      Invoke(ctx, base, view, mpList + ".lineTo", {kScrollX + 11, y});
      Invoke(ctx, base, view, mpList + ".lineTo", {kScrollX, y + dy * 11});
      Invoke(ctx, base, view, mpList + ".lineTo", {kScrollX - 11, y});
      Invoke(ctx, base, view, mpList + ".lineTo", {kScrollX - 11, y - dy * 6});
      Invoke(ctx, base, view, mpList + ".endFill", {});
    };
    if (s.first > 0) arrow(kScrollUpY, -1);
    if (s.first + kVisibleRows < count) arrow(kScrollDownY, 1);
    if (count > kVisibleRows)
      field(61, 514, 552, 252, 22, std::to_string(s.row + 1) + " / " + std::to_string(count),
            false, "center", "$UnitedSans");
    ShowNativeOptions(ctx, base, view, false);
    return true;
  }
}

int ao2::menusettings::QuickMatchIndex(PPCContext &ctx, uint8_t *base, uint8_t *pad, int target, int wheel)
{
  static Presses keys;
  static uint32_t previousView = 0;
  static int highlighted = -1;
  const auto view = PlayingMovies(base).lobby;
  if (!view || Number(ctx, base, view, "_root.QuickMatch._currentframe", 1) <= 1 ||
      !IsTrue(GetVariable(ctx, base, view, "_root.QuickMatch._visible"))) return -1;
  const std::string list = "_root.QuickMatch.ScrollList.";
  int index = int(Number(ctx, base, view, list + "IndexOfList", -1));
  if (index < 0 || index >= 5) return -1;
  if (!pad) return index;
  if (previousView != view) {
    keys = {};
    previousView = view;
    highlighted = -1;
  }
  // MoveListUp/Down rotate the labels. Keep initList's original order and
  // change only the playlist index used by the preview and confirmation.
  const int stick = LoadS16(pad + 10);
  const auto pressed = keys.Update((pad[5] & (kUp | kDown)) |
      (stick > kStickDeadzone ? kUp : stick < -kStickDeadzone ? kDown : 0));
  pad[5] &= ~(kUp | kDown);
  pad[10] = pad[11] = 0;
  int next = target >= 0 ? target : index + wheel;
  if (pressed) next = index + ((pressed & kUp) ? -1 : 1);
  next = std::clamp(next, 0, 4);
  if (next != index) {
    const int previous = index;
    SetNumber(ctx, base, view, list + "IndexOfList", next);
    index = int(Number(ctx, base, view, list + "IndexOfList", index));
    if (index != previous)
      Invoke(ctx, base, view, "_global.UnrealDataProvider.playSound", {"Play_FE_Gen_Toggle_Small"});
  }
  if (highlighted != index || wheel || pressed) {
    const auto item = list + "ListItem" + std::to_string(index + 1);
    const auto y = GetVariable(ctx, base, view, item + "._y");
    if (y.type == kTypeNumber) {
      SetNumber(ctx, base, view, list + "Selector._y", y.n);
      SetNumber(ctx, base, view, list + "ArrowOverItem", index + 1);
      for (int i = 0; i < 5; ++i)
        SetNumber(ctx, base, view, list + "ListItem" + std::to_string(i + 1) + "._alpha",
                  i == index ? 100 : 65);
      highlighted = index;
    }
  }
  return index;
}

int ao2::menusettings::VersusMaskIndex(PPCContext &ctx, uint8_t *base)
{
  const auto view = PlayingMovies(base).masks;
  if (!view) return -1;
  // selectPattern stores the actual highlighted clip, including locked
  // patterns. mSelectionIndex instead describes the equipped mask.
  auto clip = GetVariable(ctx, base, view, "_root.SelectedMaskClip._name");
  if (clip.type != kTypeString || !clip.s.starts_with("Pattern")) return -1;
  for (int i = 0; i < 20; ++i)
    if (clip.s == "Pattern" + std::to_string(i)) return i;
  return -1;
}

bool ao2::menusettings::VersusPauseVisible(uint8_t *base)
{
  const auto movies = PlayingMovies(base);
  return movies.pauseView || movies.pause || movies.ingame;
}

bool ao2::menusettings::VersusPoll(PPCContext &ctx, uint8_t *base, uint8_t *pad, int x, int y, bool click,
                                    int wheel, bool mainVisible, bool optionsVisible, bool threeRows, bool chooseOptions, bool &active)
{
  static VersusOptions s;
  static uint16_t suppress = 0;
  uint16_t buttons = uint16_t(pad[4] << 8 | pad[5]);
  suppress &= buttons;
  buttons &= ~suppress;
  pad[4] = uint8_t(buttons >> 8);
  pad[5] = uint8_t(buttons);
  // A preloaded Options movie can keep playing behind the frontend.
  // The rendered main list owns input as soon as it returns.
  auto movies = mainVisible ? MovieState{} : PlayingMovies(base);
  // The pause movie can stay loaded behind Options. Once our own list
  // replaces the three native labels it must retain input until Back.
  // First entry creates Ao3OptionsIngame. On Back it can remain loaded
  // behind Ao3Pause, so require a fresh selection to reuse that same view.
  static uint32_t dismissed = 0;
  static uint64_t requestedUntil = 0;
  const auto nowMs = GetTickCount64();
  // R opens Player Setup while the previous Ao3Options can retain 0x1000.
  // Use that flag only to choose a candidate, never to claim mouse input.
  static uint64_t lastList = 0;
  if (optionsVisible || s.settings) lastList = nowMs;
  const bool sameList = active && movies.optionsView == s.view &&
      (s.settings || (!threeRows && nowMs - lastList <= 100));
  movies.frontend = !movies.pauseView && !movies.ingame && (optionsVisible || sameList)
      ? movies.optionsView : 0u;
  if (mainVisible || (!movies.pauseView && !movies.ingame))
  {
    dismissed = 0;
    requestedUntil = 0;
  }
  if (chooseOptions && movies.pauseView)
    requestedUntil = nowMs + 2000;
  const bool requested = nowMs < requestedUntil;
  const bool matchOptions = movies.ingame && !movies.pause &&
      ((s.settings && s.view == movies.ingame) || requested ||
       (threeRows && movies.ingame != dismissed));
  // Controls can outlive its parent Ao3Options. A rendered options list
  // proves that the cached dialog no longer owns input. Our custom pages
  // hide those labels, so retain ownership only for the same pair of views.
  static uint32_t backgroundDialog = 0;
  if (!movies.frontend || movies.frontend != s.view || movies.dialogView != backgroundDialog)
    backgroundDialog = 0;
  if (movies.frontend && optionsVisible && !movies.pauseView && !movies.ingame && !s.settings)
    backgroundDialog = movies.dialogView;
  // Allow the renderer to catch up after Back, but release input if the
  // same Controls movie is reopened without allocating a new view.
  if (nowMs - lastList > 100) backgroundDialog = 0;
  const bool blocked = movies.pause && !backgroundDialog;
  auto view = matchOptions ? movies.ingame :
              (movies.pauseView || blocked || movies.ingame) ? 0u : movies.frontend;
  bool open = view && Number(ctx, base, view, "_root.Setup_Option1._width") > 0;
  const char *reason = mainVisible ? "main list (scan skipped)" :
      view ? (!open ? "Setup_Option1 missing or zero width" :
              matchOptions ? "match options" : backgroundDialog ? "frontend options over cached dialog" : "frontend options") :
      movies.pause ? "dialog or controls" : movies.pauseView ? "pause loaded" :
      movies.ingame ? "match options not selected" :
      movies.optionsView ? "cached options behind native menu" : "no eligible options movie";
  struct Trace
  {
    MovieState movies;
    uint32_t view;
    bool main, open, custom;
    bool operator==(const Trace &) const = default;
  };
  static Trace last{};
  const Trace trace{movies, view, mainVisible, open, s.settings};
  // Player Setup -> Options lands on Player Setup. The same Enter/A
  // must not select it again, even before the first list frame arrives.
  if (movies.frontend && (movies.frontend != last.movies.frontend ||
                          (view == movies.frontend && !active)) && (buttons & kA))
  {
    suppress |= kA;
    buttons &= ~kA;
    pad[4] = uint8_t(buttons >> 8);
    REXLOG_INFO("MP Options: held Enter/A suppressed on entry {:08X}", movies.frontend);
  }
  if (trace != last)
  {
    REXLOG_INFO("MP Options GFx: {}, view {:08X}->{:08X}, Ao3Options {:08X} flags {:08X}, "
                "ingame {:08X}, pause {:08X}, dialog {:08X}, active {}, custom {}, page {}",
                reason, s.view, view, movies.optionsView, movies.optionsFlags, movies.ingame,
                movies.pauseView, movies.dialogView, active, s.settings, s.page);
    last = trace;
  }
  if (!open || view != s.view)
  {
    if (active)
    {
      s.Restore(ctx, base);
      if (view && s.view == view)
      {
        Invoke(ctx, base, view, mpList + ".removeMovieClip", {});
        ShowNativeOptions(ctx, base, view, true);
      }
    }
    s = {};
    s.view = view;
    active = false;
  }
  if (!open) return false;
  if (matchOptions && !active)
  {
    if (nowMs < s.checkLayout) return false;
    // Ao3OptionsIngame is the Controls / Video / Audio screen in a match.
    // Present all pages on entry, even when the native transition consumed A.
    requestedUntil = 0;
    dismissed = 0;
    s.video = 2;
    s.settings = true;
    s.keys.Update(buttons);
    active = DrawVersus(ctx, base, s);
    REXLOG_INFO("MP pause: Ao3OptionsIngame {:08X}, custom list {}", view, active);
    if (!active)
    {
      s.settings = false;
      s.checkLayout = nowMs + 100;
      return false;
    }
    suppress |= buttons & kA;
    std::memset(pad + 4, 0, 12);
    return true;
  }
  int lx = LoadS16(pad + 8), ly = LoadS16(pad + 10);
  auto pressed = s.keys.Update(buttons | (lx > kStickDeadzone ? kRight : lx < -kStickDeadzone ? kLeft : 0) |
                               (ly > kStickDeadzone ? kUp : ly < -kStickDeadzone ? kDown : 0));
  bool redraw = false, entering = false;
  if (!s.settings)
  {
    // Ao3Options has Player Setup before Controls. Ao3OptionsIngame
    // starts with Controls. Keep the game's own actions and selector.
    const std::string option = "_root.Setup_Option";
    s.video = 3;
    const int audio = s.video + 1;
    constexpr int count = 6;
    auto row = [&](int i) { return option + std::to_string(i); };
    // The timeline can repopulate the same view after the initial poll
    // or a return from Player Setup. Keep hit testing in sync with it.
    if (s.previous < 0 || nowMs >= s.checkLayout)
    {
      const auto label = row(s.video) + ".PlaylistName.text";
      const auto text = GetVariable(ctx, base, view, label);
      const auto alpha = Number(ctx, base, view, row(s.video) + "._alpha");
      const auto audioVisible = IsTrue(GetVariable(ctx, base, view, row(audio) + "._visible"));
      double top[7]{};
      int missing = 0;
      for (int i = 1; i <= count; ++i)
      {
        const auto yPos = GetVariable(ctx, base, view, row(i) + "._y");
        if (yPos.type != kTypeNumber) { missing = i; break; }
        top[i] = yPos.n;
      }
      const bool ready = !missing && text.type == kTypeString && !text.s.empty() &&
                         top[4] > top[3] && alpha > 0;
      struct LayoutTrace
      {
        uint32_t view;
        std::string label;
        int missing;
        bool audio, ready;
        bool operator==(const LayoutTrace &) const = default;
      };
      static LayoutTrace previous{};
      const LayoutTrace layout{view, text.type == kTypeString ? text.s : "<missing>",
                               missing, audioVisible, ready};
      if (layout != previous)
      {
        REXLOG_INFO("MP Options rows: view {:08X}, Video '{}', alpha {}, Audio visible {}, "
                    "y3..6 [{}, {}, {}, {}], missing row {}, ready {}",
                    view, layout.label, alpha, audioVisible, top[3], top[4], top[5], top[6], missing, ready);
        previous = layout;
      }
      if (!ready)
        return false;
      for (int i = 1; i <= audio; ++i) s.top[i] = top[i];
      s.top[5] = top[4];
      s.top[6] = top[4] + (top[4] - top[3]);
      for (int i : {5, 6})
        if (std::abs(top[i] - s.top[i]) > 0.1)
          SetNumber(ctx, base, view, row(i) + "._y", s.top[i]);
      if (text.s != "Recomp Settings")
        SetString(ctx, base, view, label, "Recomp Settings");
      if (audioVisible)
        SetBool(ctx, base, view, row(audio) + "._visible", false);
      s.checkLayout = nowMs + 100;
      if (s.previous < 0) s.previous = 0;
      if (!active)
      {
        active = true;
        pressed = 0;
      }
    }
    // Audio and the first shifted item share a coordinate. Read the
    // native highlight independently of the arrow we reposition below.
    int current = 0;
    for (int i = 1; i <= count; ++i)
    {
      if (Number(ctx, base, view, row(i) + "._alpha") <= 85) continue;
      if (current) { current = 0; break; }
      current = i;
    }
    if (current && current != audio)
    {
      const auto arrow = Number(ctx, base, view, "_root.Selector._y");
      if (std::abs(arrow - s.top[current]) > 12)
        SetNumber(ctx, base, view, "_root.Selector._y", s.top[current] - 0.85);
    }
    const auto now = GetTickCount64();
    if (buttons & kB) { s.target = -1; s.scrollSteps = 0; return true; }
    if (now > s.expires || pressed || wheel) s.target = -1;
    if (pressed || click) s.scrollSteps = 0;
    if (!click) s.scrollSteps = std::clamp(s.scrollSteps + wheel, -5, 5);
    if (x >= 0 && (!wheel || click) && (!s.confirm || s.target < 0 || click))
    {
      s.target = -1;
      // The clip origin is the centre of the printed row (44 units apart).
      const double half = (s.top[audio] - s.top[s.video]) * 0.5;
      for (int i = 1; i <= count; ++i)
      {
        if (i == audio) continue;
        const double top = s.top[i];
        const double bottom = i == count ? top + half :
            (top + s.top[i == s.video ? i + 2 : i + 1]) * 0.5;
        if (x >= 260 && x < 1020 && y >= s.top[1] - half && y < bottom)
        {
          s.scrollSteps = 0;
          s.target = i;
          s.confirm = click;
          s.expires = now + 1500;
          break;
        }
      }
      if (click && y >= 540 && y <= 590)
      {
        if (x >= 840 && x < 980) { pad[4] = 0x20; return true; }
        if (x >= 280 && x < 420) pressed |= kA;
      }
    }
    // Never dispatch a burst of InputKey calls from a mouse move. Feed
    // one direction, release, then observe the actual native highlight.
    const bool release = s.releaseStep;
    s.releaseStep = false;
    if (!current)
    {
      pad[4] &= ~0x10;
      return true;
    }
    if (current == audio || (s.target > 0 && s.target != current) || s.scrollSteps)
    {
      int dir = s.scrollSteps ? (s.scrollSteps > 0 ? kUp : kDown) :
                s.target > 0 ? (s.target < current ? kUp : kDown) :
                (s.previous == s.video ? kDown : kUp);
      std::memset(pad + 4, 0, 12);
      // Advance as soon as GFx acknowledges a step. Only retry a stuck
      // highlight after the timeout, with a neutral poll between presses.
      if (!release && (current != s.stepFrom || now >= s.nextMove))
      {
        pad[5] = uint8_t(dir);
        ++pad[3];
        s.stepFrom = current;
        s.releaseStep = true;
        if (current != audio && s.scrollSteps)
          s.scrollSteps += s.scrollSteps > 0 ? -1 : 1;
        s.nextMove = now + 85;
      }
      if (current != audio) s.previous = current;
      return true;
    }
    s.previous = current;
    if (s.target == current && s.confirm) pressed |= kA;
    s.target = -1;
    if (current != s.video)
    {
      // Only a mouse confirmation needs a synthetic pad packet.
      if ((pressed & kA) && !(buttons & kA)) { pad[4] |= 0x10; ++pad[3]; }
      return true;
    }
    pad[4] &= ~0x10;
    if (!(pressed & kA)) return true;
    entering = s.settings = true;
    s.row = 0;
    redraw = true;
    pressed = 0;
    x = y = -1;
    click = false;
    wheel = 0;
  }
  const Page *page = s.page < 0 ? nullptr : &VersusPages()[s.page];
  int count = page ? int(page->rows.size()) : kPageCount;
  int old = s.row;
  bool hit = false;
  for (int i = 0; i < kVisibleRows && s.first + i < count; ++i)
    if (x >= 245 && x < 1025 && y >= RowTop(i) && y < RowTop(i + 1))
    {
      hit = true;
      s.row = s.first + i;
      break;
    }
  if (pressed & kUp) s.row = (s.row + count - 1) % count;
  if (pressed & kDown) s.row = (s.row + 1) % count;
  int scroll = -wheel;
  if (click && std::abs(x - kScrollX) < 20)
  {
    if (std::abs(y - kScrollUpY) < 21 && s.first > 0) scroll = -1;
    if (std::abs(y - kScrollDownY) < 21 && s.first + kVisibleRows < count) scroll = 1;
  }
  if (scroll && count > kVisibleRows)
  {
    const int first = std::clamp(s.first + scroll, 0, count - kVisibleRows);
    // Keep the highlight on the same visible line as the list moves.
    s.row += first - s.first;
    s.first = first;
  }
  redraw |= old != s.row;
  bool accept = (pressed & kA) || (click && y >= 540 && y < 593 && x >= 265 && x < 480);
  bool back = (pressed & kB) || (click && y >= 540 && y < 593 && x >= 835 && x < 1020);
  if (!page && back)
  {
    Invoke(ctx, base, view, mpList + ".removeMovieClip", {});
    ShowNativeOptions(ctx, base, view, true);
    if (matchOptions)
    {
      // Restoring native labels briefly renders the options grid again
      // while B transitions back to Pause. Release input immediately.
      dismissed = view;
      requestedUntil = 0;
      active = false;
      s = {};
      suppress |= buttons & kB;
      REXLOG_INFO("MP pause: returning input to native pause");
      std::memset(pad + 4, 0, 12);
      pad[4] = uint8_t(kB >> 8);
      ++pad[3];
      return true;
    }
    SetBool(ctx, base, view, "_root.Setup_Option" + std::to_string(s.video + 1) + "._visible", false);
    s.settings = false;
    s.previous = -1;
    suppress |= buttons & kB;
    std::memset(pad + 4, 0, 12);
    return true;
  }
  else if (!page && (accept || (hit && click)))
  {
    s.page = s.row;
    s.row = 0;
    s.saved.clear();
    for (const auto &r : VersusPages()[s.page].rows) s.saved.push_back(r.get());
    redraw = true;
  }
  else if (page && (accept || back))
  {
    if (back) s.Restore(ctx, base);
    s.failed = !back && !portsettings::WriteKeys("versus.toml", VersusValues(s.page));
    if (!s.failed)
    {
      s.row = s.page;
      s.page = -1;
    }
    redraw = true;
  }
  else if (page && ((hit && click) || (pressed & (kLeft | kRight))))
  {
    const auto &r = page->rows[s.row];
    int dir = hit && click ? (x < 867 ? -1 : 1) : (pressed & kLeft ? -1 : 1);
    Step(r, dir, r.kind == Kind::kToggle);
    ApplyVersus(ctx, base, s.page);
    redraw = true;
  }
  if (redraw)
  {
    s.first = s.page < 0 ? 0 : std::clamp(s.first, std::max(0, s.row - kVisibleRows + 1), s.row);
    active = DrawVersus(ctx, base, s);
    if (entering) REXLOG_INFO("MP options: view {:08X}, custom list {}", view, active);
    if (!active)
    {
      s.Restore(ctx, base);
      ShowNativeOptions(ctx, base, view, true);
      s.settings = false;
      return false;
    }
  }
  std::memset(pad + 4, 0, 12);
  return true;
}
