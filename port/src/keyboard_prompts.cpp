// keyboard_prompts.cpp - Keyboard keys instead of controller buttons wherever
// the game shows a button (ao2_keyboard_prompts).
//
// The game's button pictures are in a few textures, all cooked (the guest's
// data is the disc's, known by its XXH3):
//  - two Scaleform font pages (DXT5): the tutorials', hints' and HUD's
//    buttons are characters of a font, each a rectangle of its page. The
//    1024x256 page has the face buttons, the triggers and bumpers, the
//    sticks (plain and pressed), the D-pad's directions, Back and Start
//    among the letters (and the PS3's buttons, which stay); the 256x256
//    icon page has them again with the sticks' and the D-pad's eight
//    directions;
//  - textures of single buttons (DXT5, 32x32 to 128x128): the menus' button
//    bars (a button over an ink splash), the HUD's context action (A) and
//    reload (X), the sticks, Back / Start, the D-pad in several styles.
//    They were found in the game's packages (LZX-compressed .xxx: the mips
//    of their Texture2Ds, hashed as the guest has them).
// The native renderer samples a replacement instead (gpu/native/renderer.cpp,
// ReplacementPicture): the guest's picture decoded and drawn larger, each
// button cleared and the key bound to it drawn there - a square keycap in
// the style of the controller's own pictures: silver and glossy, with a
// black outline, a bevel, a reflection over the top and a heavy dark
// letter. A button over an ink splash gets the splash squared around its
// key. The key is the first key of the button's bind
// (keybind_* in mapping.toml; A is the action key, ao2_key_action), and
// every key a bind can name has its picture (CapForKey): its letters ("E",
// "F12", "ESC"), a picture for Enter, Backspace, Tab, Shift, Caps Lock and
// Space, an arrow for the arrow keys, NUM over the numpad's keys, a mouse
// with the button lit for a mouse button (the side buttons too); the
// modifiers of a bind go over its key in small letters ("SHIFT"). The left
// stick is four small keys, its directions' keys, the first over the rest; a
// direction is its key (two letters for a diagonal); the right stick is the
// mouse while the mouse aims. On a menu screen (the pause menu too) A is
// Enter and B is Esc, the other buttons the menus' keys (ao2_menu_key_*).
// Each picture is drawn again whenever its keys change (BuildPicture: once
// for each set of keys).
//
// The pictures follow player 1's hands (the runtime's rex_input_last_input):
// while a gamepad is in use the renderer samples the guest's own textures
// again; a key press or a mouse move brings the keys back.
#include "keyboard_prompts.h"
#include "mp_mode.h"
#include "cyrillic_fonts.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <future>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

#include <rex/cvar.h>
#include <rex/hash.h>
#include <rex/logging.h>

#include "action_keys.h"
#include "gpu/native/texture_loader.h"
#include "guest_call.h"
#include "ue3_reflect.h"
#include "menu_mouse.h"
#include "mouse_aim.h"
#include "split_join.h"
#include "shooter_keys.h"

REXCVAR_DEFINE_BOOL(ao2_keyboard_prompts, true, "Input",
                    "Show keyboard keys (the first key of each bind) instead of controller buttons: "
                    "tutorials, hints, the HUD, menu button bars");
REXCVAR_DEFINE_BOOL(ao2_keyboard_prompts_dump, false, "Debug",
                    "Debug: write the textures with button pictures and their replacements to the folder "
                    "keyboard_prompts_dump (BMP over a checkerboard), and every key's picture (all_keys.bmp)");
REXCVAR_DEFINE_STRING(ao2_keyboard_prompts_test, "", "Debug",
                      "Debug: a folder of base levels as the packages have them (<HASH>_*.bin): every texture "
                      "of the table found there is drawn with keys at startup and dumped (with "
                      "ao2_keyboard_prompts_dump)");

namespace ao2::prompts
{
  namespace
  {
    namespace fs = std::filesystem;

    // ---------------------------------------------------------------------
    // Keys of the binds
    // ---------------------------------------------------------------------

    std::string Trim(std::string_view s)
    {
      while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
      while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
      return std::string(s);
    }

    // The first key of a bind cvar as written in the bind ("Shift+Up"), "" if unbound.
    std::string FirstToken(const char *cvar)
    {
      std::string bind = rex::cvar::GetFlagByName(cvar);
      std::string_view rest = bind;
      while (!rest.empty())
      {
        size_t comma = rest.find(',');
        std::string key = Trim(rest.substr(0, comma));
        rest.remove_prefix(comma == std::string_view::npos ? rest.size() : comma + 1);
        // "none": nothing bound (the launcher's empty bind, as a command line
        // flag needs a value).
        if (!key.empty() && key != "none")
          return key;
      }
      return {};
    }

    // ---------------------------------------------------------------------
    // The pictures
    // ---------------------------------------------------------------------

    struct Cap
    {
      enum Kind
      {
        kKey,     // `text`, its lines split by '\n'
        kArrow,   // an arrow (`arrow`: 0 up, 1 right, 2 down, 3 left)
        kArrows,  // four arrows (the arrow keys)
        kCluster, // `parts` = the up, left, down, right keys: four small keys, the first over the rest
        kMouse,   // a mouse, `mouse` lit: 0 none, 1 left, 2 right, 3 wheel, 4 back, 5 forward (side buttons)
        kIcon,    // `icon`: a key known by its picture
      } kind = kKey;
      enum Icon
      {
        kEnter,
        kBackspace,
        kTab,
        kShift,
        kCapsLock,
        kSpace,
      };
      std::string text;
      // Small letters over the key: the modifiers held with it ("CTRL"), NUM on the numpad's keys.
      std::string sub;
      int arrow = 0, mouse = 0, icon = 0;
      std::vector<Cap> parts; // kCluster's keys; one without anything on it is not there
      bool Empty() const { return kind == kKey && text.empty() && sub.empty(); }
      // What it looks like (the pictures are drawn once for each set of keys).
      std::string Signature() const
      {
        std::string s = std::to_string(int(kind)) + ':' + text + ':' + sub + ':' + std::to_string(arrow) + ':' +
                        std::to_string(mouse) + ':' + std::to_string(icon);
        for (const Cap &p : parts)
          s += '{' + p.Signature() + '}';
        return s + ';';
      }
    };

    // A key without modifiers as the game names it (rexruntime's key table,
    // the launcher's Bindings.KeyName): its picture.
    Cap CapForKey(std::string_view key)
    {
      static const std::map<std::string, int, std::less<>> kIcons = {
          {"Return", Cap::kEnter}, {"Backspace", Cap::kBackspace}, {"Tab", Cap::kTab},
          {"Shift", Cap::kShift},  {"CapsLock", Cap::kCapsLock},   {"Space", Cap::kSpace},
      };
      static const std::map<std::string, int, std::less<>> kMouse = {
          {"LMB", 1}, {"RMB", 2}, {"MMB", 3}, {"MB4", 4}, {"MB5", 5},
      };
      static const std::map<std::string, int, std::less<>> kArrowKeys = {
          {"Up", 0}, {"Right", 1}, {"Down", 2}, {"Left", 3},
      };
      static const std::map<std::string, std::string, std::less<>> kLabels = {
          {"Escape", "ESC"},       {"Control", "CTRL"},        {"Alt", "ALT"},           {"Delete", "DEL"},
          {"Insert", "INS"},       {"Home", "HOME"},           {"End", "END"},           {"PageUp", "PG\nUP"},
          {"PageDown", "PG\nDN"},  {"Pause", "PAUSE"},         {"NumLock", "NUM\nLOCK"}, {"ScrollLock", "SCR\nLOCK"},
          {"PrintScreen", "PRT\nSC"}, {"Semicolon", ";"},      {"Quote", "'"},           {"Comma", ","},
          {"Period", "."},         {"Slash", "/"},             {"Backslash", "\\"},      {"Minus", "-"},
          {"Plus", "="},           {"Backtick", "~"},          {"LBracket", "["},        {"RBracket", "]"},
      };
      // The numpad's keys: NUM over the digit or the sign.
      static const std::map<std::string, std::string, std::less<>> kNumpad = {
          {"Plus", "+"}, {"Minus", "-"}, {"Star", "*"}, {"Slash", "/"}, {"Period", "."}, {"Decimal", "."},
      };
      Cap cap;
      constexpr std::string_view kNum = "Numpad";
      if (key.size() > kNum.size() && key.substr(0, kNum.size()) == kNum)
      {
        std::string_view rest = key.substr(kNum.size());
        cap.sub = "NUM";
        if (rest == "Enter")
        {
          cap.kind = Cap::kIcon;
          cap.icon = Cap::kEnter;
          return cap;
        }
        auto it = kNumpad.find(rest);
        cap.text = it != kNumpad.end() ? it->second : std::string(rest);
        return cap;
      }
      if (auto it = kIcons.find(key); it != kIcons.end())
      {
        cap.kind = Cap::kIcon;
        cap.icon = it->second;
      }
      else if (auto it = kMouse.find(key); it != kMouse.end())
      {
        cap.kind = Cap::kMouse;
        cap.mouse = it->second;
      }
      else if (auto it = kArrowKeys.find(key); it != kArrowKeys.end())
      {
        cap.kind = Cap::kArrow;
        cap.arrow = it->second;
      }
      else if (auto it = kLabels.find(key); it != kLabels.end())
      {
        cap.text = it->second;
      }
      else
      {
        // Letters, digits, F1..F24; a name the table above does not know as it is written.
        cap.text = std::string(key);
        for (char &ch : cap.text)
          ch = char(std::toupper(static_cast<unsigned char>(ch)));
      }
      return cap;
    }

    // A key of a bind ("Shift+Return"): the key's picture, its modifiers
    // over it ("SHIFT").
    std::optional<Cap> CapForToken(const std::string &token)
    {
      if (token.empty())
        return std::nullopt;
      // The key is after the last '+' ("+" alone, or at the end, is a key name).
      size_t plus = token.size() > 1 ? token.rfind('+', token.size() - 2) : std::string::npos;
      std::string_view key = token, mods;
      if (plus != std::string::npos)
      {
        key = std::string_view(token).substr(plus + 1);
        mods = std::string_view(token).substr(0, plus);
      }
      Cap cap = CapForKey(key);
      std::string held;
      while (!mods.empty())
      {
        size_t at = mods.find('+');
        std::string_view mod = mods.substr(0, at);
        mods.remove_prefix(at == std::string_view::npos ? mods.size() : at + 1);
        if (!held.empty())
          held += '+';
        held += mod == "Control" ? "CTRL" : mod == "Shift" ? "SHIFT" : mod == "Alt" ? "ALT" : std::string(mod);
      }
      if (!held.empty())
        cap.sub = cap.sub.empty() ? held : held + ' ' + cap.sub;
      return cap;
    }

    // Binds of the four directions of a stick or the D-pad (up, right, down, left).
    struct Directions
    {
      const char *cvars[4];
    };
    constexpr Directions kLeftStick = {{"keybind_lstick_up", "keybind_lstick_right", "keybind_lstick_down",
                                        "keybind_lstick_left"}};
    constexpr Directions kRightStick = {{"keybind_rstick_up", "keybind_rstick_right", "keybind_rstick_down",
                                         "keybind_rstick_left"}};
    constexpr Directions kDpad = {{"keybind_dpad_up", "keybind_dpad_right", "keybind_dpad_down",
                                   "keybind_dpad_left"}};

    // The picture of a stick or the D-pad: `dir` -1 all four directions, 0..7
    // up, up-right, right, ... up-left.
    std::optional<Cap> CapForDirections(const Directions &d, int dir)
    {
      std::string tokens[4];
      for (int i = 0; i < 4; ++i)
        tokens[i] = FirstToken(d.cvars[i]);
      if (dir >= 0 && dir % 2 == 0)
        return CapForToken(tokens[dir / 2]);
      if (dir >= 0)
      {
        // A diagonal: its two keys on one ("WD", "SA") when they are
        // letters, else the first of them.
        // Up or down first.
        int a = (dir - 1) / 2, b = (dir + 1) / 2 % 4;
        if (a % 2)
          std::swap(a, b);
        std::optional<Cap> first = CapForToken(tokens[a]), second = CapForToken(tokens[b]);
        auto letter = [](const std::optional<Cap> &c) {
          return c && c->kind == Cap::kKey && c->sub.empty() && c->text.size() == 1;
        };
        if (letter(first) && letter(second))
        {
          Cap cap;
          cap.text = first->text + second->text;
          return cap;
        }
        return first ? first : second;
      }
      if (tokens[0] == "Up" && tokens[1] == "Right" && tokens[2] == "Down" && tokens[3] == "Left")
      {
        Cap cap;
        cap.kind = Cap::kArrows;
        return cap;
      }
      // Each direction its own small key, W over A S D; an unbound one is left out.
      Cap cap;
      cap.kind = Cap::kCluster;
      bool any = false;
      for (int i : {0, 3, 2, 1})
      {
        std::optional<Cap> part = CapForToken(tokens[i]);
        any = any || part;
        cap.parts.push_back(part ? *part : Cap{});
      }
      if (!any)
        return std::nullopt;
      return cap;
    }

    enum Button
    {
      kA,
      kB,
      kX,
      kY,
      kLB,
      kRB,
      kLT,
      kRT,
      kL3,
      kR3,
      kBack,
      kStart,
      kLS,
      kRS,
      kDpadButton,
      kFeignDeath,
      kVault,
    };

    struct ButtonBind
    {
      const char *cvar;
      const char *unbound; // the picture of a button without a key: its name
    };
    constexpr ButtonBind kBinds[] = {
        {"ao2_key_action", "A"},
        {"keybind_b", "B"},
        {"keybind_x", "X"},
        {"keybind_y", "Y"},
        {"keybind_left_shoulder", "LB"},
        {"keybind_right_shoulder", "RB"},
        {"keybind_left_trigger", "LT"},
        {"keybind_right_trigger", "RT"},
        {"keybind_lstick_press", "L3"},
        {"keybind_rstick_press", "R3"},
        {"keybind_back", "BACK"},
        {"keybind_start", "START"},
        {nullptr, "LS"},
        {nullptr, "RS"},
        {nullptr, "D-PAD"},
        {"ao2_key_feign_death", ""},
        {"ao2_key_roll", "SPACE"},
    };

    // The menus' keys (shooter_keys.cpp) of the face buttons, bumpers and
    // triggers (kBinds' first eight).
    constexpr const char *kMenuBinds[] = {"ao2_menu_key_a",  "ao2_menu_key_b",  "ao2_menu_key_x",
                                          "ao2_menu_key_y",  "ao2_menu_key_lb", "ao2_menu_key_rb",
                                          "ao2_menu_key_lt", "ao2_menu_key_rt"};

    // Command-thread snapshot shared by all glyphs of a prompt generation.
    // The game thread can change menu state while a page is being sampled.
    bool g_prompt_menu = false, g_prompt_layer = false;

    Cap CapOf(int button, int dir)
    {
      const ButtonBind &b = kBinds[button];
      // Any menu screen (pause and statistics too): Enter confirms and Esc
      // goes back there whatever the menus' keys - Enter is A's bind and the
      // menus' A, menu_mouse.cpp turns Esc into B.
      if ((button == kA || button == kB) && g_prompt_menu)
      {
        return *CapForToken(button == kA ? "Return" : "Escape");
      }
      if (button < int(std::size(kMenuBinds)) && g_prompt_layer)
      {
        std::optional<Cap> cap = CapForToken(FirstToken(kMenuBinds[button]));
        if (cap)
        {
          return *cap;
        }
      }
      std::optional<Cap> cap;
      switch (button)
      {
      case kLS: cap = CapForDirections(kLeftStick, dir); break;
      case kRS:
        if (rex::cvar::GetFlagByName("ao2_mouse_aim") == "true")
        {
          cap = Cap{};
          cap->kind = Cap::kMouse;
        }
        else
        {
          cap = CapForDirections(kRightStick, dir);
        }
        break;
      case kDpadButton: cap = CapForDirections(kDpad, dir); break;
      case kA:
        // The action key; A itself without one (the action is A then).
        cap = CapForToken(FirstToken(b.cvar));
        if (!cap)
          cap = CapForToken(FirstToken("keybind_a"));
        break;
      default: cap = CapForToken(FirstToken(b.cvar)); break;
      }
      if (!cap)
      {
        cap = Cap{};
        cap->text = b.unbound;
      }
      return *cap;
    }

    // ---------------------------------------------------------------------
    // The textures and their buttons
    // ---------------------------------------------------------------------

    constexpr uint32_t kDxt45 = 20; // xenos::TextureFormat::k_DXT4_5

    // A texture with button pictures, by the XXH3 of its base level (the
    // disc's data: tiled, 32x32 blocks at least).
    struct Texture
    {
      uint64_t hash;
      uint32_t format, width, height, bytes; // full tiled mip, including padding
      const char *name; // for the log and the dumps
      int glyphs = -1;  // the buttons of another of them (the same picture, larger), -1 its own
      uint32_t hash_prefix = 0; // zero hashes the full mip
    };
    constexpr int kPage = 0, kIcons = 1, kButtonA = 2, kButtonB = 3, kButtonX = 4, kButtonLB = 5, kButtonRB = 6,
                  kFeignDeathPage = 7, kExtra = 8;

    // A spare character of the HUD's Xbox360_18pt font, in the empty part of page 1.
    constexpr char kFeignDeathLabel[] = "\x1f";
    constexpr int kFeignDeathX = 8, kFeignDeathY = 168, kFeignDeathSize = 26;
    constexpr Texture kTextures[] = {
        {0x93F1C75762AF0572ull, kDxt45, 1024, 256, 0x40000, "font_page"},
        {0x2E6B83722EBE61EAull, kDxt45, 256, 256, 0x10000, "icon_page"},
        {0xD074AC8E54F9E068ull, kDxt45, 64, 64, 0x4000, "button_a"},
        {0x62F1EA06A3BFE400ull, kDxt45, 64, 64, 0x4000, "button_b"},
        {0x16BDCB3911C0EB89ull, kDxt45, 64, 64, 0x4000, "button_x"},
        {0x36332D6598F76DC8ull, kDxt45, 64, 64, 0x4000, "button_lb"},
        {0x89ED1E54E04B506Bull, kDxt45, 64, 64, 0x4000, "button_rb"},
        {0x0F53852AF83D2115ull, kDxt45, 256, 256, 0x10000, "hud_font_page_1"},
        // The HUD's and the menus' other buttons (from kExtra on), found in
        // the packages: the minigame's A and X, the bars' buttons
        // in other styles and sizes, the sticks, Back / Start, the D-pad.
        {0x163B3E220A6088E0ull, kDxt45, 128, 128, 0x4000, "action_a_large"},
        {0x59FF7BF410282974ull, kDxt45, 64, 64, 0x4000, "button_a_glossy"},
        {0x0645935BCA47D1EEull, kDxt45, 128, 128, 0x4000, "button_a_small"},
        {0x9404083965C68E92ull, kDxt45, 32, 32, 0x4000, "b_A"},
        {0x3327735D985B7E88ull, kDxt45, 128, 128, 0x4000, "button_b_small"},
        {0xD23D9CE47A9E6466ull, kDxt45, 32, 32, 0x4000, "b_B"},
        {0x8A38F7ED7A1B7DAEull, kDxt45, 128, 128, 0x4000, "reload_x_large"},
        {0x4AD897C375DD9C3Aull, kDxt45, 64, 64, 0x4000, "button_x_2"},
        {0x25993CCEBE89A7ECull, kDxt45, 64, 64, 0x4000, "button_y"},
        {0xF1FC3096656897ADull, kDxt45, 64, 64, 0x4000, "button_y_2"},
        {0xF0FC588A5592C394ull, kDxt45, 64, 64, 0x4000, "button_lt_splash"},
        {0x4ADACDB9F9743C31ull, kDxt45, 64, 64, 0x4000, "button_lt"},
        {0xC0BF5A5EA3A504D8ull, kDxt45, 64, 64, 0x4000, "button_rt_splash"},
        {0x2498DCF4C3FE0F32ull, kDxt45, 64, 128, 0x4000, "button_rt_tall"},
        {0x9E2090BDB1AF501Aull, kDxt45, 64, 64, 0x4000, "button_rt"},
        {0x451CE0D9D406AFDAull, kDxt45, 128, 64, 0x4000, "button_lb_blank"},
        {0x570ABE9F5A9BE198ull, kDxt45, 128, 64, 0x4000, "button_rb_blank"},
        {0xAB82C3B0663BDB5Aull, kDxt45, 64, 64, 0x4000, "button_ls_dark"},
        {0x83C83B43897F36B4ull, kDxt45, 64, 64, 0x4000, "button_ls"},
        {0xC35A09ED8511816Bull, kDxt45, 64, 64, 0x4000, "button_rs_dark"},
        {0x020B0BFA492290FAull, kDxt45, 64, 64, 0x4000, "button_rs"},
        {0xF974BB97B8DB22C0ull, kDxt45, 64, 64, 0x4000, "button_ls_press"},
        {0x98FEB52E14B0D93Bull, kDxt45, 128, 128, 0x4000, "button_l3_splash"},
        {0xD834D5211EA9B5FFull, kDxt45, 64, 64, 0x4000, "button_l3"},
        {0xEF31138D793C58AAull, kDxt45, 64, 64, 0x4000, "button_l_press"},
        {0x1CF759477398C2EFull, kDxt45, 64, 64, 0x4000, "button_rs_press"},
        {0x7F6FE8F9E91D2FD6ull, kDxt45, 128, 128, 0x4000, "button_r3_splash"},
        {0x5DFD121BB7E0E8D1ull, kDxt45, 64, 64, 0x4000, "button_r3"},
        {0xD6051F5322EF0A14ull, kDxt45, 64, 64, 0x4000, "button_r_press"},
        {0x00167A92B03593D2ull, kDxt45, 64, 64, 0x4000, "button_back"},
        {0x0609674C8C8F45BDull, kDxt45, 64, 64, 0x4000, "button_back_grey"},
        {0xB81798EC70EE8721ull, kDxt45, 64, 64, 0x4000, "button_back_round"},
        {0xF3F0CC431606FFD7ull, kDxt45, 64, 64, 0x4000, "button_start_round"},
        {0xA4CFEBF48F2D5796ull, kDxt45, 64, 64, 0x4000, "button_dpad"},
        {0xA5C76AB50D517EB7ull, kDxt45, 64, 64, 0x4000, "button_dpad_dark"},
        // The HUD's X (reload, picking up a weapon) and Y, its right stick,
        // the minigame's B and Y, the menus' RS, Back, LT and RT in the
        // single player's packages.
        {0x91545256D18C9767ull, kDxt45, 128, 128, 0x4000, "action_x"},
        {0x94295940DA27BA2Bull, kDxt45, 128, 128, 0x4000, "action_y"},
        {0x1812CA13F6F5A046ull, kDxt45, 128, 128, 0x4000, "button_r3_splash_2"},
        {0xCCC409D8C06FA1EDull, kDxt45, 128, 128, 0x4000, "minigame_b"},
        {0x2E3A9B36FE572F78ull, kDxt45, 128, 128, 0x4000, "minigame_y"},
        {0x2B6C5FACE9AC581Eull, kDxt45, 64, 64, 0x4000, "button_rs_2"},
        {0x9B814DC187556815ull, kDxt45, 64, 64, 0x4000, "button_back_grey_2"},
        {0x1BE4BFF98C02A465ull, kDxt45, 64, 128, 0x4000, "button_lt_tall"},
        {0x4DF350AB354E13AEull, kDxt45, 64, 128, 0x4000, "button_rt_tall_2"},
        {0xEAD918995DAFACB9ull, kDxt45, 64, 64, 0x4000, "button_b_mp", kButtonB},
        // The font page with the Cyrillic letters (cyrillic_fonts.cpp, the
        // Russian text): 1024x512, its first 256 rows the disc's page as
        // it was, the tutorials' and hints' buttons in them.
        {0x93F1C75762AF0572ull, kDxt45, 1024, 512, 0x80000, "font_page_ru", kPage, 0x40000},
    };
    // DXT5 stores 16 bytes per 4x4 block, tiled in 32x32 blocks.
    static_assert([] {
      for (const auto &t : kTextures)
        if (t.bytes < ((t.width + 127) & ~127u) * ((t.height + 127) & ~127u) || t.hash_prefix > t.bytes)
          return false;
      return true;
    }(), "Prompt decoder needs the entire tiled mip");

    // A button picture: x0..y1 in texels, cleared; the key goes in the
    // middle, a square as high as the picture (or as wide, if narrower), or
    // `size` texels (a row of buttons with and without arrows: the button's
    // own size). `erase`: what of it is cleared - all of it, the disc in it
    // (a button over a splash: the key's corners reach the splash), or its
    // light texels (a white button over a splash, which stays).
    enum Erase
    {
      kRect,
      kDisc,
      kBright,
    };
    struct Glyph
    {
      int texture;
      int x0, y0, x1, y1;
      int button, dir; // dir: -1 none, 0..7 up, up-right, ... up-left
      int erase = kRect;
      int size = 0;
    };
    constexpr int kN = 0, kNE = 1, kE = 2, kSE = 3, kS = 4, kSW = 5, kW = 6, kNW = 7;
    constexpr Glyph kGlyphs[] = {
        {kFeignDeathPage, kFeignDeathX, kFeignDeathY, kFeignDeathX + kFeignDeathSize, kFeignDeathY + kFeignDeathSize,
         kFeignDeath, -1, kRect, kFeignDeathSize - 4},
        {kFeignDeathPage, 72, kFeignDeathY, 72 + kFeignDeathSize, kFeignDeathY + kFeignDeathSize, kA, -1, kRect, kFeignDeathSize - 4},
        {kFeignDeathPage, 40, kFeignDeathY, 40 + kFeignDeathSize, kFeignDeathY + kFeignDeathSize, kVault, -1, kRect, kFeignDeathSize - 4},
        // The font page (the PS3's buttons stay).
        {kPage, 7, 7, 26, 34, kLT, -1},
        {kPage, 40, 7, 59, 34, kRT, -1},
        {kPage, 68, 6, 96, 32, kL3, -1},
        {kPage, 100, 6, 128, 32, kR3, -1},
        {kPage, 167, 3, 198, 35, kY, -1},
        {kPage, 348, 3, 380, 36, kX, -1},
        {kPage, 383, 2, 415, 35, kA, -1},
        {kPage, 453, 2, 485, 35, kB, -1},
        {kPage, 321, 45, 349, 66, kLS, -1},
        {kPage, 355, 45, 381, 69, kLS, -1},
        {kPage, 385, 45, 413, 66, kRS, -1},
        {kPage, 416, 45, 442, 69, kRS, -1},
        {kPage, 4, 79, 44, 101, kRB, -1},
        {kPage, 936, 45, 976, 67, kLB, -1},
        {kPage, 273, 76, 297, 101, kDpadButton, kN},
        {kPage, 302, 77, 326, 102, kDpadButton, kS},
        {kPage, 366, 77, 391, 100, kDpadButton, kE},
        {kPage, 398, 77, 423, 100, kDpadButton, kW},
        {kPage, 446, 109, 476, 132, kDpadButton, kE},
        {kPage, 483, 109, 512, 132, kDpadButton, kW},
        {kPage, 504, 3, 529, 31, kDpadButton, kS},
        {kPage, 533, 3, 558, 32, kDpadButton, kN},
        {kPage, 463, 165, 491, 189, kStart, -1},
        {kPage, 496, 165, 526, 189, kBack, -1},
        // The icon page.
        {kIcons, 45, 56, 71, 75, kBack, -1, kRect, 18},
        {kIcons, 77, 56, 102, 75, kStart, -1, kRect, 18},
        {kIcons, 107, 56, 132, 75, kBack, -1, kRect, 18},
        {kIcons, 151, 56, 176, 75, kStart, -1, kRect, 18},
        {kIcons, 200, 55, 226, 81, kA, -1},
        {kIcons, 227, 55, 253, 81, kB, -1},
        {kIcons, 195, 107, 221, 134, kX, -1},
        {kIcons, 222, 107, 247, 134, kY, -1},
        {kIcons, 0, 80, 19, 107, kRS, -1, kRect, 20},
        {kIcons, 19, 80, 39, 107, kRS, kN, kRect, 20},
        {kIcons, 39, 80, 61, 107, kRS, kNE, kRect, 20},
        {kIcons, 61, 80, 86, 107, kRS, kE, kRect, 20},
        {kIcons, 86, 80, 108, 107, kRS, kSE, kRect, 20},
        {kIcons, 108, 80, 130, 107, kRS, kS, kRect, 20},
        {kIcons, 130, 80, 153, 107, kRS, kSW, kRect, 20},
        {kIcons, 153, 80, 179, 107, kRS, kW, kRect, 20},
        {kIcons, 179, 80, 201, 107, kRS, kNW, kRect, 20},
        {kIcons, 201, 80, 222, 107, kLS, -1, kRect, 20},
        {kIcons, 222, 80, 246, 107, kLS, kN, kRect, 20},
        {kIcons, 0, 107, 20, 137, kLS, kNE, kRect, 20},
        {kIcons, 20, 107, 45, 137, kLS, kE, kRect, 20},
        {kIcons, 45, 107, 68, 137, kLS, kSE, kRect, 20},
        {kIcons, 68, 107, 90, 137, kLS, kS, kRect, 20},
        {kIcons, 90, 107, 113, 137, kLS, kSW, kRect, 20},
        {kIcons, 113, 107, 140, 137, kLS, kW, kRect, 20},
        {kIcons, 140, 107, 164, 137, kLS, kNW, kRect, 20},
        {kIcons, 37, 136, 58, 159, kLT, -1},
        {kIcons, 58, 136, 80, 159, kRT, -1},
        {kIcons, 81, 137, 108, 158, kLB, -1},
        {kIcons, 108, 137, 136, 158, kRB, -1},
        {kIcons, 80, 160, 110, 191, kR3, -1, kRect, 22},
        {kIcons, 110, 166, 140, 191, kRS, -1, kRect, 22},
        {kIcons, 141, 160, 172, 191, kL3, -1, kRect, 22},
        {kIcons, 172, 166, 203, 191, kLS, -1, kRect, 22},
        {kIcons, 204, 163, 228, 188, kDpadButton, -1, kRect, 20},
        {kIcons, 230, 158, 254, 188, kDpadButton, kN, kRect, 20},
        {kIcons, 2, 188, 27, 215, kDpadButton, kNE, kRect, 20},
        {kIcons, 27, 189, 54, 215, kDpadButton, kE, kRect, 20},
        {kIcons, 54, 189, 79, 218, kDpadButton, kSE, kRect, 20},
        {kIcons, 79, 189, 102, 219, kDpadButton, kS, kRect, 20},
        {kIcons, 102, 189, 128, 217, kDpadButton, kSW, kRect, 20},
        {kIcons, 128, 189, 155, 215, kDpadButton, kW, kRect, 20},
        {kIcons, 155, 188, 182, 215, kDpadButton, kNW, kRect, 20},
        {kIcons, 206, 189, 228, 215, kLT, -1},
        {kIcons, 228, 189, 251, 215, kRT, -1},
        {kIcons, 0, 217, 28, 239, kLB, -1},
        {kIcons, 28, 217, 56, 239, kRB, -1},
        // The menus' buttons: the disc and its rim, the splash stays.
        {kButtonA, 13, 15, 53, 55, kA, -1, kDisc},
        {kButtonB, 12, 14, 54, 56, kB, -1, kDisc},
        {kButtonX, 12, 15, 53, 55, kX, -1, kDisc},
        {kButtonLB, 3, 17, 61, 47, kLB, -1},
        {kButtonRB, 3, 17, 61, 47, kRB, -1},
        {kExtra + 0, 17, 22, 108, 115, kA, -1, kDisc},
        {kExtra + 1, 12, 14, 54, 57, kA, -1, kDisc},
        {kExtra + 2, 42, 41, 88, 88, kA, -1, kDisc},
        {kExtra + 3, 0, 0, 32, 32, kA, -1},
        {kExtra + 4, 40, 37, 89, 88, kB, -1, kDisc},
        {kExtra + 5, 0, 0, 32, 32, kB, -1},
        {kExtra + 6, 12, 13, 112, 115, kX, -1, kDisc},
        {kExtra + 7, 12, 14, 54, 57, kX, -1, kDisc},
        {kExtra + 8, 12, 15, 54, 55, kY, -1, kDisc},
        {kExtra + 9, 11, 14, 56, 58, kY, -1, kDisc},
        {kExtra + 10, 23, 13, 44, 50, kLT, -1, kBright},
        {kExtra + 11, 20, 10, 43, 50, kLT, -1},
        {kExtra + 12, 23, 13, 44, 50, kRT, -1, kBright},
        {kExtra + 13, 10, 22, 54, 104, kRT, -1},
        {kExtra + 14, 20, 10, 43, 50, kRT, -1},
        {kExtra + 15, 21, 13, 108, 51, kLB, -1},
        {kExtra + 16, 21, 13, 108, 48, kRB, -1},
        {kExtra + 17, 11, 13, 54, 52, kLS, -1},
        {kExtra + 18, 11, 17, 53, 47, kLS, -1},
        {kExtra + 19, 4, 8, 59, 58, kRS, -1},
        {kExtra + 20, 11, 13, 54, 52, kRS, -1},
        {kExtra + 21, 9, 14, 55, 51, kL3, -1},
        {kExtra + 22, 33, 29, 99, 106, kL3, -1, kBright},
        {kExtra + 23, 9, 9, 56, 56, kL3, -1},
        {kExtra + 24, 11, 12, 53, 52, kL3, -1},
        {kExtra + 25, 3, 10, 60, 56, kR3, -1},
        {kExtra + 26, 29, 27, 105, 115, kR3, -1, kBright},
        {kExtra + 27, 9, 9, 56, 56, kR3, -1},
        {kExtra + 28, 11, 12, 53, 52, kR3, -1},
        {kExtra + 29, 11, 17, 53, 46, kBack, -1},
        {kExtra + 30, 6, 12, 56, 54, kBack, -1},
        {kExtra + 31, 14, 16, 52, 48, kBack, -1},
        {kExtra + 32, 14, 17, 52, 48, kStart, -1},
        {kExtra + 33, 9, 0, 53, 62, kDpadButton, -1},
        {kExtra + 34, 5, 4, 59, 59, kDpadButton, -1},
        {kExtra + 35, 41, 39, 89, 87, kX, -1, kDisc},
        {kExtra + 36, 42, 40, 89, 87, kY, -1, kDisc},
        {kExtra + 37, 33, 29, 99, 106, kR3, -1, kBright},
        {kExtra + 38, 18, 23, 108, 113, kB, -1, kDisc},
        {kExtra + 39, 11, 15, 108, 108, kY, -1, kDisc},
        {kExtra + 40, 11, 17, 53, 47, kRS, -1},
        {kExtra + 41, 6, 12, 56, 54, kBack, -1},
        {kExtra + 42, 10, 22, 54, 104, kLT, -1},
        {kExtra + 43, 10, 22, 54, 104, kRT, -1},
    };

    // Replacement texels per guest texel.
    constexpr int kScale = 4;

    // ---------------------------------------------------------------------
    // Drawing
    // ---------------------------------------------------------------------

    struct Color
    {
      float r, g, b;
    };

    Color Lerp(Color a, Color b, float t)
    {
      return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
    }

    // Straight-alpha RGBA float canvas, "over" compositing.
    struct Canvas
    {
      int w, h;
      std::vector<float> px; // r, g, b, a
      Canvas(int width, int height) : w(width), h(height), px(size_t(width) * height * 4, 0.0f) {}
      void Blend(int x, int y, Color c, float coverage)
      {
        if (x < 0 || y < 0 || x >= w || y >= h || coverage <= 0.0f)
          return;
        float *p = &px[(size_t(y) * w + x) * 4];
        float a = std::min(coverage, 1.0f), da = p[3];
        float oa = a + da * (1.0f - a);
        if (oa <= 0.0f)
          return;
        p[0] = (c.r * a + p[0] * da * (1.0f - a)) / oa;
        p[1] = (c.g * a + p[1] * da * (1.0f - a)) / oa;
        p[2] = (c.b * a + p[2] * da * (1.0f - a)) / oa;
        p[3] = oa;
      }
      // Takes away `coverage` of what is there.
      void Erase(int x, int y, float coverage)
      {
        if (x < 0 || y < 0 || x >= w || y >= h)
          return;
        px[(size_t(y) * w + x) * 4 + 3] *= 1.0f - std::clamp(coverage, 0.0f, 1.0f);
      }
    };

    struct Box
    {
      float x0, y0, x1, y1;
      Box Inset(float l, float t, float r, float b) const { return {x0 + l, y0 + t, x1 - r, y1 - b}; }
      float W() const { return x1 - x0; }
      float H() const { return y1 - y0; }
      float Cx() const { return (x0 + x1) * 0.5f; }
      float Cy() const { return (y0 + y1) * 0.5f; }
    };

    // Signed distance from a point to a rounded box.
    float RoundBoxDistance(const Box &b, float radius, float px, float py)
    {
      radius = std::min({radius, b.W() * 0.5f, b.H() * 0.5f});
      float qx = std::abs(px - b.Cx()) - (b.W() * 0.5f - radius), qy = std::abs(py - b.Cy()) - (b.H() * 0.5f - radius);
      float outside = std::hypot(std::max(qx, 0.0f), std::max(qy, 0.0f));
      return outside + std::min(std::max(qx, qy), 0.0f) - radius;
    }

    // Fills a rounded box; `paint(t)` gives the color and its opacity at a
    // row (t 0 at the top, 1 at the bottom).
    template <typename Paint>
    void FillRoundBox(Canvas &c, const Box &b, float radius, Paint paint)
    {
      for (int y = int(std::floor(b.y0)); y < int(std::ceil(b.y1)); ++y)
      {
        for (int x = int(std::floor(b.x0)); x < int(std::ceil(b.x1)); ++x)
        {
          float px = x + 0.5f, py = y + 0.5f;
          float coverage = std::clamp(0.5f - RoundBoxDistance(b, radius, px, py), 0.0f, 1.0f);
          if (coverage <= 0.0f)
            continue;
          auto [color, opacity] = paint(std::clamp((py - b.y0) / b.H(), 0.0f, 1.0f));
          c.Blend(x, y, color, coverage * opacity);
        }
      }
    }

    void FillRoundBox(Canvas &c, const Box &b, float radius, Color color)
    {
      FillRoundBox(c, b, radius, [&](float) { return std::pair{color, 1.0f}; });
    }

    // A triangle pointing in `dir` (0 up, 1 right, 2 down, 3 left), centered
    // at (cx, cy), `size` from tip to base; 4x4 samples per pixel.
    void FillArrow(Canvas &c, float cx, float cy, float size, int dir, Color color)
    {
      // Up-pointing, then rotated.
      float h = size, half = size * 0.62f;
      float pts[3][2] = {{0.0f, -h * 0.5f}, {half, h * 0.5f}, {-half, h * 0.5f}};
      for (auto &p : pts)
      {
        float x = p[0], y = p[1];
        for (int i = 0; i < dir; ++i)
        {
          float t = x;
          x = -y;
          y = t;
        }
        p[0] = cx + x;
        p[1] = cy + y;
      }
      auto edge = [](const float *a, const float *b, float x, float y) {
        return (b[0] - a[0]) * (y - a[1]) - (b[1] - a[1]) * (x - a[0]);
      };
      float area = edge(pts[0], pts[1], pts[2][0], pts[2][1]);
      int x0 = int(std::floor(std::min({pts[0][0], pts[1][0], pts[2][0]}))),
          x1 = int(std::ceil(std::max({pts[0][0], pts[1][0], pts[2][0]})));
      int y0 = int(std::floor(std::min({pts[0][1], pts[1][1], pts[2][1]}))),
          y1 = int(std::ceil(std::max({pts[0][1], pts[1][1], pts[2][1]})));
      for (int y = y0; y < y1; ++y)
      {
        for (int x = x0; x < x1; ++x)
        {
          int inside = 0;
          for (int sy = 0; sy < 4; ++sy)
          {
            for (int sx = 0; sx < 4; ++sx)
            {
              float px = x + (sx + 0.5f) / 4.0f, py = y + (sy + 0.5f) / 4.0f;
              float e0 = edge(pts[0], pts[1], px, py), e1 = edge(pts[1], pts[2], px, py),
                    e2 = edge(pts[2], pts[0], px, py);
              if (area > 0 ? (e0 >= 0 && e1 >= 0 && e2 >= 0) : (e0 <= 0 && e1 <= 0 && e2 <= 0))
                ++inside;
            }
          }
          c.Blend(x, y, color, inside / 16.0f);
        }
      }
    }

    // GDI text: the heavy letters of the controller's own pictures (Arial Black).
    struct TextRenderer
    {
      HDC dc = nullptr;
      TextRenderer() { dc = CreateCompatibleDC(nullptr); }
      ~TextRenderer()
      {
        if (dc)
          DeleteDC(dc);
      }
      TextRenderer(const TextRenderer &) = delete;
      TextRenderer &operator=(const TextRenderer &) = delete;
      HFONT MakeFont(int height)
      {
        return CreateFontW(-height, 0, 0, 0, FW_BLACK, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                           CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial Black");
      }
      static std::wstring Wide(const std::string &s) { return std::wstring(s.begin(), s.end()); }
      static std::vector<std::wstring> Lines(const std::string &s)
      {
        std::vector<std::wstring> lines;
        size_t at = 0;
        while (true)
        {
          size_t nl = s.find('\n', at);
          lines.push_back(Wide(s.substr(at, nl == std::string::npos ? std::string::npos : nl - at)));
          if (nl == std::string::npos)
            return lines;
          at = nl + 1;
        }
      }
      // The label's coverage in a w x h box, its letters (not its lines) centered.
      std::vector<float> Coverage(const std::string &text, int height, int w, int h)
      {
        std::vector<float> out(size_t(w) * h);
        // Drawn into a larger box, then moved to the middle of this one.
        int bw = w * 2, bh = h * 2;
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = bw;
        bi.bmiHeader.biHeight = -bh;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void *bits = nullptr;
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp)
          return out;
        HGDIOBJ old_bmp = SelectObject(dc, bmp);
        std::memset(bits, 0, size_t(bw) * bh * 4);
        HFONT font = MakeFont(height);
        HGDIOBJ old_font = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        // Lines as close as capitals allow.
        std::vector<std::wstring> lines = Lines(text);
        int line_h = int(std::lround(height * 0.82f));
        int top = (bh - line_h * int(lines.size())) / 2 - (height - line_h) / 2;
        for (size_t i = 0; i < lines.size(); ++i)
        {
          RECT r = {0, top + int(i) * line_h, bw, top + int(i) * line_h + height * 2};
          DrawTextW(dc, lines[i].c_str(), int(lines[i].size()), &r, DT_CENTER | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
        }
        GdiFlush();
        const uint8_t *px = static_cast<const uint8_t *>(bits);
        int x0 = bw, y0 = bh, x1 = -1, y1 = -1;
        for (int y = 0; y < bh; ++y)
        {
          for (int x = 0; x < bw; ++x)
          {
            if (px[(size_t(y) * bw + x) * 4 + 1] > 8)
            {
              x0 = std::min(x0, x);
              x1 = std::max(x1, x);
              y0 = std::min(y0, y);
              y1 = std::max(y1, y);
            }
          }
        }
        if (x1 >= 0)
        {
          int dx = (w - (x1 - x0 + 1)) / 2 - x0, dy = (h - (y1 - y0 + 1)) / 2 - y0;
          for (int y = 0; y < h; ++y)
          {
            for (int x = 0; x < w; ++x)
            {
              int sx = x - dx, sy = y - dy;
              if (sx >= 0 && sy >= 0 && sx < bw && sy < bh)
              {
                const uint8_t *p = &px[(size_t(sy) * bw + sx) * 4];
                out[size_t(y) * w + x] = std::max({p[0], p[1], p[2]}) / 255.0f;
              }
            }
          }
        }
        SelectObject(dc, old_font);
        DeleteObject(font);
        SelectObject(dc, old_bmp);
        DeleteObject(bmp);
        return out;
      }
      int Width(const std::string &text, int height)
      {
        HFONT font = MakeFont(height);
        HGDIOBJ old = SelectObject(dc, font);
        int width = 0;
        for (const std::wstring &line : Lines(text))
        {
          SIZE size = {};
          GetTextExtentPoint32W(dc, line.c_str(), int(line.size()), &size);
          width = std::max(width, int(size.cx));
        }
        SelectObject(dc, old);
        DeleteObject(font);
        return width;
      }
    };

    constexpr Color kInk = {0.02f, 0.02f, 0.02f};
    constexpr Color kWhite = {1.0f, 1.0f, 1.0f};
    constexpr Color kLit = {1.0f, 0.62f, 0.1f};
    // The keycap, silver as the controller's white pictures (LT, Back): the
    // face light in the middle, darker to its edge, the bevel lit from the
    // top left.
    constexpr Color kFaceLight = {0.97f, 0.97f, 0.97f};
    constexpr Color kFaceDark = {0.42f, 0.43f, 0.45f};
    constexpr Color kBevelLight = {0.92f, 0.92f, 0.93f};
    constexpr Color kBevelDark = {0.25f, 0.25f, 0.27f};
    constexpr Color kLetterTop = {0.22f, 0.22f, 0.23f};
    constexpr Color kLetterBottom = {0.0f, 0.0f, 0.0f};

    // Fills a rounded box, `paint(px, py)` giving the color and opacity at a point.
    template <typename Paint>
    void PaintRoundBox(Canvas &c, const Box &b, float radius, Paint paint)
    {
      for (int y = int(std::floor(b.y0)); y < int(std::ceil(b.y1)); ++y)
      {
        for (int x = int(std::floor(b.x0)); x < int(std::ceil(b.x1)); ++x)
        {
          float px = x + 0.5f, py = y + 0.5f;
          float coverage = std::clamp(0.5f - RoundBoxDistance(b, radius, px, py), 0.0f, 1.0f);
          if (coverage <= 0.0f)
            continue;
          auto [color, opacity] = paint(px, py);
          c.Blend(x, y, color, coverage * opacity);
        }
      }
    }

    // Box blur of a w x h coverage by `r` pixels, twice (close to a gaussian).
    std::vector<float> Blur(std::vector<float> a, int w, int h, int r)
    {
      if (r <= 0)
        return a;
      std::vector<float> t(a.size());
      auto pass = [&](const std::vector<float> &src, std::vector<float> &dst, int n, int lines, size_t step,
                      size_t line_step) {
        for (int l = 0; l < lines; ++l)
        {
          const float *s = &src[size_t(l) * line_step];
          float *d = &dst[size_t(l) * line_step];
          for (int i = 0; i < n; ++i)
          {
            float acc = 0.0f;
            for (int k = std::max(i - r, 0); k <= std::min(i + r, n - 1); ++k)
              acc += s[size_t(k) * step];
            d[size_t(i) * step] = acc / float(2 * r + 1);
          }
        }
      };
      for (int p = 0; p < 2; ++p)
      {
        pass(a, t, w, h, 1, size_t(w));
        pass(t, a, h, w, size_t(w), 1);
      }
      return a;
    }

    // A w x h coverage at (x0, y0) as the controller's own letters: dark
    // with a gradient, a soft shadow under it and a light edge along its
    // top. `s`: the key's side.
    void DrawInk(Canvas &c, const std::vector<float> &cov, int x0, int y0, int w, int h, float s)
    {
      int sx = int(std::lround(s * 0.02f)), sy = int(std::lround(s * 0.025f));
      std::vector<float> shadow = Blur(cov, w, h, std::max(1, int(std::lround(s * 0.015f))));
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
          c.Blend(x0 + x + sx, y0 + y + sy, kInk, shadow[size_t(y) * w + x] * 0.35f);
      int edge = std::max(1, int(std::lround(s * 0.02f)));
      for (int y = 0; y < h; ++y)
      {
        Color fill = Lerp(kLetterTop, kLetterBottom, std::clamp(float(y) / float(h), 0.0f, 1.0f));
        for (int x = 0; x < w; ++x)
        {
          float v = cov[size_t(y) * w + x];
          c.Blend(x0 + x, y0 + y, fill, v);
          float above = y >= edge ? cov[size_t(y - edge) * w + x] : 0.0f;
          c.Blend(x0 + x, y0 + y, kWhite, std::max(v - above, 0.0f) * 0.35f);
        }
      }
    }

    // `label` in `box` at `height` pixels (smaller if it does not fit), heavy
    // letters (DrawInk). `s`: the key's side.
    void DrawLabel(Canvas &c, TextRenderer &text, const Box &box, const std::string &label, int height, float s)
    {
      int w = int(std::ceil(box.W())), h = int(std::ceil(box.H()));
      if (w <= 0 || h <= 0 || label.empty())
        return;
      int room = int(box.W() * 0.8f);
      int tw = text.Width(label, height);
      if (tw > room)
        height = std::max(4, height * room / std::max(tw, 1));
      std::vector<float> cov = text.Coverage(label, height, w, h);
      DrawInk(c, cov, int(std::floor(box.x0)), int(std::floor(box.y0)), w, h, s);
    }

    using Point = std::array<float, 2>;

    // Distance from (px, py) to the segment a-b.
    float SegmentDistance(const Point &a, const Point &b, float px, float py)
    {
      float dx = b[0] - a[0], dy = b[1] - a[1];
      float len2 = dx * dx + dy * dy;
      float t = len2 > 0.0f ? std::clamp(((px - a[0]) * dx + (py - a[1]) * dy) / len2, 0.0f, 1.0f) : 0.0f;
      return std::hypot(px - (a[0] + dx * t), py - (a[1] + dy * t));
    }

    // A line through `pts` (`closed`: back to the first), `width` thick with
    // round joins, into a coverage.
    void StrokeLines(std::vector<float> &cov, int w, int h, const std::vector<Point> &pts, bool closed, float width)
    {
      size_t n = pts.size(), segments = closed ? n : n - 1;
      for (int y = 0; y < h; ++y)
      {
        for (int x = 0; x < w; ++x)
        {
          float d = 1e9f;
          for (size_t i = 0; i < segments; ++i)
            d = std::min(d, SegmentDistance(pts[i], pts[(i + 1) % n], x + 0.5f, y + 0.5f));
          float &v = cov[size_t(y) * w + x];
          v = std::max(v, std::clamp(width * 0.5f + 0.5f - d, 0.0f, 1.0f));
        }
      }
    }

    // A filled polygon (even-odd) into a coverage, 4x4 samples per pixel.
    void FillPolygon(std::vector<float> &cov, int w, int h, const std::vector<Point> &pts)
    {
      for (int y = 0; y < h; ++y)
      {
        for (int x = 0; x < w; ++x)
        {
          int inside = 0;
          for (int k = 0; k < 16; ++k)
          {
            float px = x + (k % 4 + 0.5f) / 4.0f, py = y + (k / 4 + 0.5f) / 4.0f;
            bool in = false;
            for (size_t i = 0, j = pts.size() - 1; i < pts.size(); j = i++)
            {
              const Point &a = pts[i], &b = pts[j];
              if ((a[1] > py) != (b[1] > py) && px < (b[0] - a[0]) * (py - a[1]) / (b[1] - a[1]) + a[0])
                in = !in;
            }
            inside += in;
          }
          float &v = cov[size_t(y) * w + x];
          v = std::max(v, inside / 16.0f);
        }
      }
    }

    // A key known by its picture (Enter's bent arrow, Shift's hollow arrow...)
    // in `box`, in the letters' ink. `s`: the key's side.
    void DrawIcon(Canvas &c, const Box &box, int icon, float s)
    {
      int w = int(std::ceil(box.W())), h = int(std::ceil(box.H()));
      if (w <= 0 || h <= 0)
        return;
      std::vector<float> cov(size_t(w) * h);
      // Drawn in a square of side m around the box's middle, -0.5..0.5.
      float m = std::min(box.W(), box.H()) * 0.78f, cx = w * 0.5f, cy = h * 0.5f;
      auto at = [&](std::initializer_list<Point> unit) {
        std::vector<Point> pts;
        for (const Point &p : unit)
          pts.push_back({cx + p[0] * m, cy + p[1] * m});
        return pts;
      };
      float line = m * 0.12f;
      switch (icon)
      {
      case Cap::kEnter:
        // Down from the top right, then left to an arrowhead.
        StrokeLines(cov, w, h, at({{0.34f, -0.30f}, {0.34f, 0.10f}, {-0.16f, 0.10f}}), false, line);
        FillPolygon(cov, w, h, at({{-0.42f, 0.10f}, {-0.12f, -0.14f}, {-0.12f, 0.34f}}));
        break;
      case Cap::kBackspace:
        StrokeLines(cov, w, h, at({{0.40f, 0.0f}, {-0.16f, 0.0f}}), false, line);
        FillPolygon(cov, w, h, at({{-0.42f, 0.0f}, {-0.12f, -0.24f}, {-0.12f, 0.24f}}));
        break;
      case Cap::kTab:
        // An arrow to a bar.
        StrokeLines(cov, w, h, at({{-0.40f, 0.0f}, {0.12f, 0.0f}}), false, line);
        FillPolygon(cov, w, h, at({{0.34f, 0.0f}, {0.06f, -0.24f}, {0.06f, 0.24f}}));
        StrokeLines(cov, w, h, at({{0.42f, -0.26f}, {0.42f, 0.26f}}), false, line);
        break;
      case Cap::kShift:
        StrokeLines(cov, w, h,
                    at({{0.0f, -0.40f}, {0.38f, 0.02f}, {0.17f, 0.02f}, {0.17f, 0.38f}, {-0.17f, 0.38f},
                        {-0.17f, 0.02f}, {-0.38f, 0.02f}}),
                    true, line * 0.8f);
        break;
      case Cap::kCapsLock:
        // Shift's arrow, smaller, over a bar.
        StrokeLines(cov, w, h,
                    at({{0.0f, -0.42f}, {0.34f, -0.06f}, {0.15f, -0.06f}, {0.15f, 0.18f}, {-0.15f, 0.18f},
                        {-0.15f, -0.06f}, {-0.34f, -0.06f}}),
                    true, line * 0.8f);
        FillPolygon(cov, w, h, at({{-0.19f, 0.28f}, {0.19f, 0.28f}, {0.19f, 0.42f}, {-0.19f, 0.42f}}));
        break;
      case Cap::kSpace:
        StrokeLines(cov, w, h, at({{-0.40f, -0.06f}, {-0.40f, 0.16f}, {0.40f, 0.16f}, {0.40f, -0.06f}}), false,
                    line);
        break;
      default: break;
      }
      DrawInk(c, cov, int(std::floor(box.x0)), int(std::floor(box.y0)), w, h, s);
    }

    void DrawMouse(Canvas &c, const Box &cell, int lit)
    {
      float h = cell.H(), w = h * 0.66f, outline = std::max(1.5f, h * 0.07f);
      // The side buttons stick out on the left: the mouse a little to the right then.
      bool side = lit == 4 || lit == 5;
      float cx = cell.Cx() + (side ? w * 0.16f : 0.0f);
      Box body = {cx - w * 0.5f, cell.y0, cx + w * 0.5f, cell.y1};
      if (side)
      {
        // Forward (MB5) over back (MB4), the lit one orange.
        for (int b = 0; b < 2; ++b)
        {
          float y0 = body.y0 + h * (b == 0 ? 0.36f : 0.60f);
          Box button = {body.x0 - w * 0.34f, y0, body.x0 + w * 0.2f, y0 + h * 0.2f};
          FillRoundBox(c, button, h * 0.06f, kInk);
          bool on = (b == 0) == (lit == 5);
          FillRoundBox(c, button.Inset(outline * 0.8f, outline * 0.8f, outline * 0.8f, outline * 0.8f),
                       h * 0.03f, on ? kLit : Color{0.75f, 0.75f, 0.77f});
        }
      }
      float radius = w * 0.5f;
      FillRoundBox(c, body, radius, kInk);
      Box inner = body.Inset(outline, outline, outline, outline);
      float inner_radius = radius - outline;
      FillRoundBox(c, inner, inner_radius, [](float t) {
        return std::pair{Lerp(Color{0.98f, 0.98f, 0.98f}, Color{0.6f, 0.6f, 0.62f}, t), 1.0f};
      });
      float split = body.y0 + h * 0.46f;
      // The lit button: the part of the body's inside left / right of the middle, above the split.
      auto fill_part = [&](float px0, float py0, float px1, float py1, Color color) {
        for (int y = int(std::floor(py0)); y < int(std::ceil(py1)); ++y)
        {
          for (int x = int(std::floor(px0)); x < int(std::ceil(px1)); ++x)
          {
            float coverage = std::clamp(0.5f - RoundBoxDistance(inner, inner_radius, x + 0.5f, y + 0.5f), 0.0f, 1.0f);
            c.Blend(x, y, color, coverage);
          }
        }
      };
      if (lit == 1)
        fill_part(inner.x0, inner.y0, cx, split, kLit);
      else if (lit == 2)
        fill_part(cx, inner.y0, inner.x1, split, kLit);
      float seam = std::max(1.0f, h * 0.06f);
      fill_part(inner.x0, split - seam * 0.5f, inner.x1, split + seam * 0.5f, kInk);
      fill_part(cx - seam * 0.5f, inner.y0, cx + seam * 0.5f, split, kInk);
      // The wheel, larger when it is the button.
      float wheel_w = lit == 3 ? w * 0.2f : w * 0.12f;
      Box wheel = {cx - wheel_w, body.y0 + h * (lit == 3 ? 0.06f : 0.12f), cx + wheel_w,
                   body.y0 + h * (lit == 3 ? 0.40f : 0.34f)};
      FillRoundBox(c, wheel, wheel_w, kInk);
      if (lit == 3)
        FillRoundBox(c, wheel.Inset(seam, seam, seam, seam), wheel_w - seam, kLit);
    }

    // A keycap in `b`, silver and glossy as the controller's own pictures:
    // a soft shadow under it, a black outline, a bevel lit from the top
    // left, the face light in the middle and darker to its edge with a glow
    // low in it. Returns the face (DrawReflection goes over what is on it).
    Box DrawKeycap(Canvas &c, const Box &b)
    {
      float s = std::min(b.W(), b.H()), radius = s * 0.24f;
      float cx = b.Cx(), cy = b.Cy(), soft = s * 0.06f;
      Box shadow = {b.x0 + s * 0.02f, b.y0 + s * 0.05f, b.x1 + s * 0.02f, b.y1 + s * 0.05f};
      Box around = shadow.Inset(-soft * 2, -soft * 2, -soft * 2, -soft * 2);
      for (int y = int(std::floor(around.y0)); y < int(std::ceil(around.y1)); ++y)
        for (int x = int(std::floor(around.x0)); x < int(std::ceil(around.x1)); ++x)
          c.Blend(x, y, kInk,
                  0.6f * std::clamp(0.5f - RoundBoxDistance(shadow, radius, x + 0.5f, y + 0.5f) / soft, 0.0f, 1.0f));
      FillRoundBox(c, b, radius, kInk);
      float o = s * 0.045f;
      PaintRoundBox(c, b.Inset(o, o, o, o), radius - o, [&](float px, float py) {
        float t = std::clamp(((px - cx) + (py - cy)) / (s * 1.1f) + 0.5f, 0.0f, 1.0f);
        return std::pair{Lerp(kBevelLight, kBevelDark, t), 1.0f};
      });
      float bev = s * 0.085f;
      Box face = b.Inset(bev, bev, bev, bev);
      float half = s * 0.5f - bev;
      PaintRoundBox(c, face, radius - bev, [&](float px, float py) {
        float d = std::clamp(-RoundBoxDistance(face, radius - bev, px, py) / half, 0.0f, 1.0f);
        Color color = Lerp(kFaceDark, kFaceLight, std::pow(d, 0.55f));
        float gx = (px - cx) / (s * 0.36f), gy = (py - (cy + s * 0.2f)) / (s * 0.22f);
        return std::pair{Lerp(color, kWhite, 0.5f * std::exp(-(gx * gx + gy * gy))), 1.0f};
      });
      return face;
    }

    // The keycap's reflection: a white crescent over the top of its face,
    // fading downwards (over the label, as on the controller's buttons).
    void DrawReflection(Canvas &c, const Box &b)
    {
      float s = std::min(b.W(), b.H()), radius = s * 0.24f, bev = s * 0.085f;
      Box face = b.Inset(bev, bev, bev, bev);
      Box band = {face.x0 + bev * 0.6f, b.Cy() - s * 0.39f, face.x1 - bev * 0.6f, b.Cy() + s * 0.05f};
      PaintRoundBox(c, band, radius * 0.8f, [&](float px, float py) {
        float t = std::clamp((py - b.y0) / (s * 0.5f), 0.0f, 1.0f);
        float inside = std::clamp(0.5f - RoundBoxDistance(face, radius - bev, px, py), 0.0f, 1.0f);
        return std::pair{kWhite, 0.55f * std::pow(1.0f - t, 1.5f) * inside};
      });
    }

    // What is on a key's face: `cap` (not a cluster) on `face`, the key's side `s`.
    void DrawFace(Canvas &c, TextRenderer &text, const Cap &cap, Box face, float s)
    {
      if (!cap.sub.empty())
      {
        // The small letters along the top, the key under them.
        Box top = {face.x0, face.y0 + s * 0.03f, face.x1, face.y0 + face.H() * 0.3f};
        DrawLabel(c, text, top, cap.sub, int(s * 0.17f), s);
        face = face.Inset(face.W() * 0.08f, face.H() * 0.26f, face.W() * 0.08f, 0);
      }
      // The size of what is on it, against an empty face's.
      float k = std::min(face.W(), face.H()) / std::max(s - s * 0.17f, 1.0f);
      switch (cap.kind)
      {
      case Cap::kKey:
      {
        size_t longest = 0, lines = 1;
        for (size_t at = 0, len = 0; at <= cap.text.size(); ++at, ++len)
        {
          if (at == cap.text.size() || cap.text[at] == '\n')
          {
            longest = std::max(longest, len);
            lines += at < cap.text.size();
            len = size_t(-1);
          }
        }
        float h = longest <= 1 ? 0.62f : longest == 2 ? 0.44f : longest == 3 ? 0.34f : longest == 4 ? 0.27f : 0.22f;
        if (lines > 1)
          h = std::min(h, 0.30f);
        DrawLabel(c, text, face.Inset(0, s * 0.02f, 0, 0), cap.text, int(s * h * std::min(k * 1.15f, 1.0f)), s);
        break;
      }
      case Cap::kIcon: DrawIcon(c, face, cap.icon, s); break;
      case Cap::kArrow: FillArrow(c, face.Cx(), face.Cy(), face.H() * 0.5f, cap.arrow, kInk); break;
      case Cap::kArrows:
      {
        float a = face.H() * 0.24f, d = face.H() * 0.26f;
        FillArrow(c, face.Cx(), face.Cy() - d, a, 0, kInk);
        FillArrow(c, face.Cx() + d, face.Cy(), a, 1, kInk);
        FillArrow(c, face.Cx(), face.Cy() + d, a, 2, kInk);
        FillArrow(c, face.Cx() - d, face.Cy(), a, 3, kInk);
        break;
      }
      case Cap::kMouse:
      {
        float m = std::min(face.W(), face.H()) * 0.82f;
        DrawMouse(c, Box{face.Cx() - m * 0.5f, face.Cy() - m * 0.5f, face.Cx() + m * 0.5f, face.Cy() + m * 0.5f},
                  cap.mouse);
        break;
      }
      default: break;
      }
    }

    // A square keycap centered in `cell`, as large as it allows, with `cap` on it.
    void DrawCap(Canvas &c, TextRenderer &text, const Cap &cap, const Box &cell)
    {
      if (cap.kind == Cap::kCluster)
      {
        // Four small square keys, the first over the middle of the other
        // three: as large as the whole cell allows (it is wider than high).
        float k = std::min(cell.W() / 3.0f, cell.H() / 2.0f), gap = k * 0.03f;
        float x0 = cell.Cx() - k * 1.5f, y1 = cell.Cy();
        Box boxes[4] = {{x0 + k + gap, y1 - k + gap, x0 + 2 * k - gap, y1 - gap}};
        for (int i = 0; i < 3; ++i)
          boxes[1 + i] = {x0 + i * k + gap, y1 + gap, x0 + (i + 1) * k - gap, y1 + k - gap};
        for (size_t i = 0; i < 4 && i < cap.parts.size(); ++i)
        {
          if (!cap.parts[i].Empty())
            DrawCap(c, text, cap.parts[i], boxes[i]);
        }
        return;
      }
      float s = std::min(cell.W(), cell.H());
      Box b = {cell.Cx() - s * 0.5f, cell.Cy() - s * 0.5f, cell.Cx() + s * 0.5f, cell.Cy() + s * 0.5f};
      Box face = DrawKeycap(c, b);
      DrawFace(c, text, cap, face, s);
      DrawReflection(c, b);
    }

    // A guest DXT5 texture (tiled, 16-bit big-endian words, the pitch 32
    // blocks at least) as straight-alpha RGBA.
    std::vector<float> DecodeDxt5(const uint8_t *guest, int width, int height)
    {
      int bw = width / 4, bh = height / 4;
      uint32_t pitch = uint32_t((std::max(bw, 32) + 31) & ~31);
      std::vector<float> out(size_t(width) * height * 4);
      for (int by = 0; by < bh; ++by)
      {
        for (int bx = 0; bx < bw; ++bx)
        {
          const uint8_t *src = guest + ao2::gpu::TiledOffset2D(bx, by, pitch, 4);
          uint8_t b[16];
          for (int i = 0; i < 16; i += 2)
          {
            b[i] = src[i + 1];
            b[i + 1] = src[i];
          }
          uint16_t c0 = uint16_t(b[8] | (b[9] << 8)), c1 = uint16_t(b[10] | (b[11] << 8));
          uint32_t cbits = uint32_t(b[12]) | (uint32_t(b[13]) << 8) | (uint32_t(b[14]) << 16) | (uint32_t(b[15]) << 24);
          auto rgb = [](uint16_t v) {
            return std::array<float, 3>{float((v >> 11) & 31) / 31.0f, float((v >> 5) & 63) / 63.0f,
                                        float(v & 31) / 31.0f};
          };
          std::array<float, 3> p[4] = {rgb(c0), rgb(c1)};
          for (int k = 0; k < 3; ++k)
          {
            p[2][k] = (2 * p[0][k] + p[1][k]) / 3.0f;
            p[3][k] = (p[0][k] + 2 * p[1][k]) / 3.0f;
          }
          int alpha[8];
          int a0 = b[0], a1 = b[1];
          alpha[0] = a0;
          alpha[1] = a1;
          if (a0 > a1)
          {
            for (int i = 0; i < 6; ++i)
              alpha[2 + i] = ((6 - i) * a0 + (i + 1) * a1) / 7;
          }
          else
          {
            for (int i = 0; i < 4; ++i)
              alpha[2 + i] = ((4 - i) * a0 + (i + 1) * a1) / 5;
            alpha[6] = 0;
            alpha[7] = 255;
          }
          uint64_t abits = 0;
          for (int i = 0; i < 6; ++i)
            abits |= uint64_t(b[2 + i]) << (8 * i);
          for (int i = 0; i < 16; ++i)
          {
            float *d = &out[((size_t(by) * 4 + i / 4) * width + bx * 4 + i % 4) * 4];
            const auto &col = p[(cbits >> (2 * i)) & 3];
            d[0] = col[0];
            d[1] = col[1];
            d[2] = col[2];
            d[3] = float(alpha[(abits >> (3 * i)) & 7]) / 255.0f;
          }
        }
      }
      return out;
    }

    // Bilinear upscale of a straight-alpha picture (premultiplied while filtering).
    void Upscale(const std::vector<float> &src, int sw, int sh, Canvas &dst)
    {
      int scale = dst.w / sw;
      for (int y = 0; y < dst.h; ++y)
      {
        float sy = (y + 0.5f) / scale - 0.5f;
        int y0 = std::clamp(int(std::floor(sy)), 0, sh - 1), y1 = std::min(y0 + 1, sh - 1);
        float fy = std::clamp(sy - std::floor(sy), 0.0f, 1.0f);
        for (int x = 0; x < dst.w; ++x)
        {
          float sx = (x + 0.5f) / scale - 0.5f;
          int x0 = std::clamp(int(std::floor(sx)), 0, sw - 1), x1 = std::min(x0 + 1, sw - 1);
          float fx = std::clamp(sx - std::floor(sx), 0.0f, 1.0f);
          float acc[4] = {};
          auto add = [&](int xx, int yy, float wgt) {
            const float *s = &src[(size_t(yy) * sw + xx) * 4];
            acc[0] += s[0] * s[3] * wgt;
            acc[1] += s[1] * s[3] * wgt;
            acc[2] += s[2] * s[3] * wgt;
            acc[3] += s[3] * wgt;
          };
          add(x0, y0, (1 - fx) * (1 - fy));
          add(x1, y0, fx * (1 - fy));
          add(x0, y1, (1 - fx) * fy);
          add(x1, y1, fx * fy);
          float *d = &dst.px[(size_t(y) * dst.w + x) * 4];
          d[3] = acc[3];
          for (int k = 0; k < 3; ++k)
            d[k] = acc[3] > 0 ? acc[k] / acc[3] : 0.0f;
        }
      }
    }

    // The keycap's corners: radius over half its side (DrawKeycap: 0.24 of the side).
    constexpr float kCapCorner = 0.48f;

    // The half side of the keycap-shaped rounded square through a point
    // (dx, dy) from its center.
    float CapRadius(float dx, float dy)
    {
      float ax = std::abs(dx), ay = std::abs(dy), lo = 0.0f, hi = ax + ay;
      for (int i = 0; i < 24; ++i)
      {
        float mid = (lo + hi) * 0.5f, inner = mid * (1.0f - kCapCorner);
        float qx = std::max(ax - inner, 0.0f), qy = std::max(ay - inner, 0.0f);
        bool inside = ax <= mid && ay <= mid && std::hypot(qx, qy) <= mid * kCapCorner;
        (inside ? hi : lo) = mid;
      }
      return hi;
    }

    // What was round around (cx, cy) becomes keycap-shaped up to `r` (each
    // circle there moves to the keycap's outline of its radius), less
    // and less so out to `r` x 1.7, where the picture stays as it was
    // (bilinear).
    void SquareAround(Canvas &c, float cx, float cy, float r)
    {
      std::vector<float> src = c.px;
      auto texel = [&](int x, int y) {
        x = std::clamp(x, 0, c.w - 1);
        y = std::clamp(y, 0, c.h - 1);
        return &src[(size_t(y) * c.w + x) * 4];
      };
      for (int y = 0; y < c.h; ++y)
      {
        for (int x = 0; x < c.w; ++x)
        {
          float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
          float len = std::hypot(dx, dy), square = CapRadius(dx, dy);
          if (len <= 0.0f)
            continue;
          float k = std::clamp((r * 1.7f - square) / (r * 0.7f), 0.0f, 1.0f);
          k = k * k * (3.0f - 2.0f * k);
          // The point on the circle of that radius, the same direction.
          float radius = len + (square - len) * k;
          float sx = cx + dx * radius / len - 0.5f, sy = cy + dy * radius / len - 0.5f;
          int x0 = int(std::floor(sx)), y0 = int(std::floor(sy));
          float fx = sx - x0, fy = sy - y0;
          float acc[4] = {};
          for (int k = 0; k < 4; ++k)
          {
            const float *s = texel(x0 + k % 2, y0 + k / 2);
            float wgt = (k % 2 ? fx : 1 - fx) * (k / 2 ? fy : 1 - fy);
            acc[0] += s[0] * s[3] * wgt;
            acc[1] += s[1] * s[3] * wgt;
            acc[2] += s[2] * s[3] * wgt;
            acc[3] += s[3] * wgt;
          }
          float *d = &c.px[(size_t(y) * c.w + x) * 4];
          d[3] = acc[3];
          for (int k = 0; k < 3; ++k)
            d[k] = acc[3] > 0 ? acc[k] / acc[3] : 0.0f;
        }
      }
    }

    // Debugging (ao2_keyboard_prompts_dump): a straight-alpha picture over a
    // grey checkerboard, as a 24-bit BMP in keyboard_prompts_dump\.
    void WriteDump(const std::string &name, const float *px, int w, int h)
    {
      std::error_code ec;
      fs::path dir = fs::current_path(ec) / "keyboard_prompts_dump";
      fs::create_directories(dir, ec);
      int row = (w * 3 + 3) & ~3;
      std::vector<uint8_t> file(54 + size_t(row) * h);
      auto put32 = [&](size_t at, uint32_t v) { std::memcpy(&file[at], &v, 4); };
      file[0] = 'B';
      file[1] = 'M';
      put32(2, uint32_t(file.size()));
      put32(10, 54);
      put32(14, 40);
      put32(18, uint32_t(w));
      put32(22, uint32_t(h));
      file[26] = 1;
      file[28] = 24;
      put32(34, uint32_t(size_t(row) * h));
      for (int y = 0; y < h; ++y)
      {
        uint8_t *out = &file[54 + size_t(h - 1 - y) * row];
        for (int x = 0; x < w; ++x)
        {
          const float *p = px + (size_t(y) * w + x) * 4;
          float bg = ((x / 8 + y / 8) & 1) ? 0.30f : 0.40f;
          for (int k = 0; k < 3; ++k)
          {
            float v = std::clamp(p[2 - k], 0.0f, 1.0f) * p[3] + bg * (1.0f - p[3]);
            out[x * 3 + k] = uint8_t(v * 255.0f + 0.5f);
          }
        }
      }
      std::ofstream(dir / (name + ".bmp"), std::ios::binary).write(reinterpret_cast<const char *>(file.data()),
                                                                     std::streamsize(file.size()));
    }

    // Debugging (ao2_keyboard_prompts_dump): every key a bind can name, and
    // a few with modifiers, as the buttons get them, in all_keys.bmp.
    void DumpAllKeys()
    {
      std::vector<std::string> tokens;
      for (char ch = 'A'; ch <= 'Z'; ++ch)
        tokens.push_back(std::string(1, ch));
      for (char ch = '0'; ch <= '9'; ++ch)
        tokens.push_back(std::string(1, ch));
      for (int i = 1; i <= 24; ++i)
        tokens.push_back("F" + std::to_string(i));
      for (int i = 0; i <= 9; ++i)
        tokens.push_back("Numpad" + std::to_string(i));
      for (const char *name :
           {"NumpadPlus", "NumpadMinus", "NumpadStar", "NumpadSlash", "NumpadPeriod", "NumpadEnter", "Backtick",
            "Minus", "Plus", "LBracket", "RBracket", "Semicolon", "Quote", "Comma", "Period", "Slash", "Backslash",
            "Escape", "Tab", "CapsLock", "Shift", "Control", "Alt", "Space", "Return", "Backspace", "Insert",
            "Delete", "Home", "End", "PageUp", "PageDown", "Up", "Down", "Left", "Right", "Pause", "NumLock",
            "ScrollLock", "LMB", "RMB", "MMB", "MB4", "MB5", "Shift+E", "Control+Return", "Alt+F4",
            "Control+Shift+Numpad5"})
        tokens.push_back(name);
      std::vector<Cap> caps;
      for (const std::string &token : tokens)
        caps.push_back(*CapForToken(token));
      Cap wasd;
      wasd.kind = Cap::kCluster;
      for (const char *key : {"W", "A", "S", "D"})
        wasd.parts.push_back(CapForKey(key));
      Cap keys = wasd;
      keys.parts = {CapForKey("Up"), CapForKey("Left"), Cap{}, CapForKey("Right")};
      caps.push_back(wasd);
      caps.push_back(keys);
      Cap arrows;
      arrows.kind = Cap::kArrows;
      caps.push_back(arrows);
      Cap mouse;
      mouse.kind = Cap::kMouse;
      caps.push_back(mouse);
      constexpr int kCell = 96, kColumns = 12;
      int rows = int((caps.size() + kColumns - 1) / kColumns);
      Canvas canvas{kCell * kColumns, kCell * rows};
      TextRenderer text;
      for (size_t i = 0; i < caps.size(); ++i)
      {
        float x = float(int(i) % kColumns * kCell), y = float(int(i) / kColumns * kCell);
        DrawCap(canvas, text, caps[i], Box{x + 8, y + 8, x + kCell - 8, y + kCell - 8});
      }
      WriteDump("all_keys", canvas.px.data(), canvas.w, canvas.h);
    }

    // ---------------------------------------------------------------------
    // Keys or the controller's buttons
    // ---------------------------------------------------------------------

    std::atomic<bool> g_keys{true};
    // Registry callbacks can run on a different thread, under the registry
    // lock. Only mark the layout dirty. Sample keys on the command thread.
    std::atomic<bool> g_bindings_changed{false};

    void WatchBindings()
    {
      auto watch = [](const char *name) {
        rex::cvar::RegisterChangeCallback(name, [](std::string_view, std::string_view) {
          g_bindings_changed.store(true, std::memory_order_release);
        });
      };
      for (const auto &bind : kBinds)
        if (bind.cvar)
          watch(bind.cvar);
      for (auto name : kMenuBinds)
        watch(name);
      for (const auto &directions : {kLeftStick, kRightStick, kDpad})
        for (auto name : directions.cvars)
          watch(name);
      watch("keybind_a");
      watch("ao2_mouse_aim");
      watch("ao2_keyboard_prompts");
    }

    std::atomic<uint32_t> g_generation{0};

    bool KeysShown()
    {
      return REXCVAR_GET(ao2_keyboard_prompts) && g_keys.load(std::memory_order_relaxed);
    }

    // What player 1 used last (rexruntime.dll's rex_input_last_input): 0
    // nothing yet, 1 keyboard / mouse, 2 a gamepad; 0 from a runtime without it.
    uint32_t LastInput()
    {
      using Fn = uint32_t (*)();
      static Fn fn = []() -> Fn {
        HMODULE runtime = GetModuleHandleW(L"rexruntime.dll");
        return runtime ? reinterpret_cast<Fn>(GetProcAddress(runtime, "rex_input_last_input")) : nullptr;
      }();
      return fn ? fn() : 0;
    }

    bool HudUsesKeyboard(const uint8_t *base, uint32_t hud_item)
    {
      if (!REXCVAR_GET(ao2_keyboard_prompts))
        return false;
      if (!ao2::split::Playing())
        return LastInput() != 2;

      using ao2::guest::LoadU32;
      uint32_t keyboard = ao2::mouse::KeyboardUser();
      uint32_t controller = LoadU32(base, hud_item + 128);
      uint32_t engine = LoadU32(base, ao2::guest::kEngine);
      uint32_t players = engine ? LoadU32(base, engine + 820) : 0;
      int32_t count = players ? int32_t(LoadU32(base, engine + 824)) : 0;
      for (int32_t i = 0; keyboard < 4 && controller && i < std::min(count, 4); ++i)
      {
        uint32_t player = LoadU32(base, players + i * 4);
        if (player && LoadU32(base, player + 64) == controller)
          return LoadU32(base, player + 96) == keyboard;
      }
      return false;
    }

    // Font 6 is Xbox360_18pt (sub_8291A5C0). Define the spare character before
    // the HUD measures it, so the description follows the new keycap's width.
    bool InstallHudGlyph(uint8_t *base, char code, uint32_t x)
    {
      using ao2::guest::LoadU32;
      using ao2::guest::StoreU32;
      uint32_t engine = LoadU32(base, ao2::guest::kEngine);
      uint32_t fonts = engine && LoadU32(base, engine + 164) > 6 ? LoadU32(base, engine + 160) : 0;
      uint32_t font = fonts ? LoadU32(base, fonts + 6 * 4) : 0;
      if (!font || LoadU32(base, font + 64) != 256 || LoadU32(base, font + 76) != 2 ||
          LoadU32(base, font + 144) != 0)
        return false;

      constexpr uint32_t kCharacterSize = 20;
      uint32_t characters = LoadU32(base, font + 60);
      if (!characters)
        return false;
      uint32_t lb = characters + '_' * kCharacterSize;
      if (LoadU32(base, lb) != 81 || LoadU32(base, lb + 4) != 136 ||
          LoadU32(base, lb + 8) != 27 || LoadU32(base, lb + 12) != 26 || base[lb + 16] != 0)
        return false;

      uint32_t glyph = characters + code * kCharacterSize;
      if (LoadU32(base, glyph + 12) != 0)
        return LoadU32(base, glyph) == x && LoadU32(base, glyph + 4) == kFeignDeathY &&
               LoadU32(base, glyph + 8) == kFeignDeathSize && LoadU32(base, glyph + 12) == kFeignDeathSize &&
               base[glyph + 16] == 1;
      StoreU32(base, glyph, x);
      StoreU32(base, glyph + 4, kFeignDeathY);
      StoreU32(base, glyph + 8, kFeignDeathSize);
      base[glyph + 16] = 1; // Texture2D_1, the font's second texture.
      StoreU32(base, glyph + 12, kFeignDeathSize);
      return true;
    }
  } // namespace

  bool KeyboardInputActive() { return LastInput() != 2; }

  void Tick()
  {
    static const bool watching = (WatchBindings(), true);
    (void)watching;
    static bool sheet = false;
    if (!sheet && REXCVAR_GET(ao2_keyboard_prompts_dump))
    {
      sheet = true;
      DumpAllKeys();
    }
    static bool tested = false;
    if (!tested && !REXCVAR_GET(ao2_keyboard_prompts_test).empty())
    {
      tested = true;
      std::error_code ec;
      for (const auto &entry : fs::directory_iterator(fs::path(REXCVAR_GET(ao2_keyboard_prompts_test)), ec))
      {
        std::string file = entry.path().filename().string();
        for (size_t i = 0; i < std::size(kTextures); ++i)
        {
          char prefix[20];
          std::snprintf(prefix, sizeof(prefix), "%016llX_", (unsigned long long)kTextures[i].hash);
          if (file.rfind(prefix, 0) != 0)
            continue;
          std::ifstream in(entry.path(), std::ios::binary);
          std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
          const Texture &t = kTextures[i];
          if (PictureOf(t.format, t.width, t.height, data.data(), uint32_t(data.size())) != int(i) ||
              !BuildPicture(int(i), data.data(), false))
            REXLOG_WARN("keyboard_prompts: {} in the test folder does not match", t.name);
        }
      }
    }
    // Split-screen in a level with the keyboard in one player's hands: our
    // pictures are made (the keyboard player's part), the renderer draws the
    // guest's own in the other part (SplitRegions).
    float k[4], p[4];
    bool split = SplitRegions(k, p);
    bool keys = split || KeyboardInputActive();
    // Split-screen, a menu on the whole screen (pause, the shop): the button
    // pictures of the player who opened it - who pressed last when it came
    // up - until it goes.
    static bool menu_was = false;
    static uint32_t opener = 0;
    bool menu_now = !split && ao2::split::Playing() && ao2::menumouse::MenuUp();
    if (menu_now && !menu_was)
    {
      opener = ao2::split::LastPresser();
      REXLOG_INFO("keyboard_prompts: split-screen menu opened, last press player {}, keyboard user {}",
                  opener + 1, ao2::mouse::KeyboardUser());
    }
    // A shop can temporarily cover another menu. Preserve that menu's
    // opener and resolve their current device again after the shop closes.
    if (menu_now)
    {
      int owner = ao2::menumouse::ShopOwner();
      keys = (owner >= 0 ? uint32_t(owner) : opener) == ao2::mouse::KeyboardUser();
    }
    static bool split_logged = false;
    if (ao2::split::Playing() && (split != split_logged))
    {
      REXLOG_INFO("keyboard_prompts: split-screen halves {} (menu up {})", split ? "on" : "off",
                  ao2::menumouse::MenuUp());
    }
    split_logged = split;
    menu_was = menu_now;
    static bool was_split = false;
    bool changed = keys != g_keys.exchange(keys, std::memory_order_relaxed) || split != was_split;
    was_split = split;
    // The menus' keys came or went, or a menu screen (Enter / Esc): other
    // keys on the same buttons.
    bool now_layer = ao2::shooterkeys::MenuLayer();
    bool now_menu = ao2::menumouse::MenuUp();
    changed = changed || ((now_layer != g_prompt_layer || now_menu != g_prompt_menu) && keys);
    g_prompt_layer = now_layer;
    g_prompt_menu = now_menu;
    changed |= g_bindings_changed.exchange(false, std::memory_order_acquire);
    if (changed)
    {
      g_generation.fetch_add(1, std::memory_order_release);
    }
  }

  uint32_t Generation() { return g_generation.load(std::memory_order_acquire); }

  bool SplitRegions(float keys[4], float pad[4])
  {
    if (ao2::mp::IsVersus() || !REXCVAR_GET(ao2_keyboard_prompts) || !ao2::split::Playing() || ao2::menumouse::MenuUp())
    {
      return false;
    }
    uint32_t keyboard = ao2::mouse::KeyboardUser();
    if (keyboard > 1)
    {
      return false; // nobody has the keyboard: the controller's buttons everywhere
    }
    // The 40th Day splits the screen side by side: player 1 on the left.
    static const float kHalves[2][4] = {{0.0f, 0.0f, 0.5f, 1.0f}, {0.5f, 0.0f, 1.0f, 1.0f}};
    std::memcpy(keys, kHalves[keyboard], sizeof(kHalves[0]));
    std::memcpy(pad, kHalves[1 - keyboard], sizeof(kHalves[0]));
    return true;
  }

  bool MayBeButton(uint32_t format, uint32_t width, uint32_t height)
  {
    if (!REXCVAR_GET(ao2_keyboard_prompts))
      return false;
    for (const Texture &t : kTextures)
      if (t.format == format && t.width == width && t.height == height)
        return true;
    return false;
  }

  int PictureOf(uint32_t format, uint32_t width, uint32_t height, const uint8_t *guest_data, uint32_t size)
  {
    if (!KeysShown() || !guest_data)
      return -1;
    std::optional<uint64_t> hash;
    uint32_t hashed_bytes = 0;
    for (size_t i = 0; i < std::size(kTextures); ++i)
    {
      const Texture &t = kTextures[i];
      if (t.format != format || t.width != width || t.height != height || size < t.bytes)
        continue;
      const uint32_t length = t.hash_prefix ? t.hash_prefix : t.bytes;
      if (!hash || hashed_bytes != length)
      {
        hash = XXH3_64bits(guest_data, length);
        hashed_bytes = length;
      }
      if (*hash == t.hash)
        return int(i);
    }
    return -1;
  }

  std::shared_ptr<const Picture> BuildPicture(int index, const uint8_t *guest_data, bool async)
  {
    if (!KeysShown() || index < 0 || index >= int(std::size(kTextures)) || !guest_data)
      return {};
    // The keys on its buttons now (the binds, a menu screen's Enter / Esc,
    // the menus' keys): drawn once for each set of them, the textures are
    // the disc's.
    const int page = kTextures[index].glyphs >= 0 ? kTextures[index].glyphs : index;
    std::vector<Cap> caps;
    std::string keys = std::to_string(index) + '|';
    for (const Glyph &g : kGlyphs)
    {
      if (g.texture != page)
        continue;
      caps.push_back(CapOf(g.button, g.dir));
      keys += caps.back().Signature();
    }
    // A rebind during CapOf can mix two layouts. Tick will consume the
    // notification and request a consistent page on the next frame.
    if (async && g_bindings_changed.load(std::memory_order_acquire))
      return {};
    // Cache access and input sampling stay on the command thread. Only one
    // large canvas is built at a time, from a private copy of the guest mip.
    static std::map<std::string, std::shared_ptr<const Picture>> built;
    static size_t built_bytes = 0;
    static std::future<std::shared_ptr<const Picture>> task;
    static std::string task_key;
    auto store = [](const std::string &key, std::shared_ptr<const Picture> picture) {
      size_t bytes = 0;
      for (const auto &level : picture->levels)
        bytes += level.size();
      if (built_bytes + bytes > (256u << 20))
      {
        built.clear();
        built_bytes = 0;
      }
      built_bytes += bytes;
      built.emplace(key, picture);
      return picture;
    };
    const bool dump = REXCVAR_GET(ao2_keyboard_prompts_dump);
    if (task.valid() && (((!async || dump) && task_key == keys) ||
                         task.wait_for(std::chrono::seconds(0)) == std::future_status::ready))
      store(task_key, task.get());
    if (auto it = built.find(keys); it != built.end())
      return it->second;

    const auto &texture = kTextures[index];
    const bool background = async && !dump && texture.width * texture.height >= 65536;
    if (background && task.valid())
      return {};
    auto draw = [index, page, caps = std::move(caps), dump](const uint8_t *guest_data) {
      const auto &t = kTextures[index];
      auto picture = std::make_shared<Picture>();
      const auto width = picture->width = t.width * kScale;
      const auto height = picture->height = t.height * kScale;
      auto &levels = picture->levels;
      auto &rgba = levels.emplace_back();
      std::vector<float> original = DecodeDxt5(guest_data, int(t.width), int(t.height));
      if (dump)
        WriteDump(std::string(t.name) + "_original", original.data(), int(t.width), int(t.height));
      Canvas canvas{int(width), int(height)};
      Upscale(original, int(t.width), int(t.height), canvas);
      TextRenderer text;
      size_t next_cap = 0;
      for (const Glyph &g : kGlyphs)
      {
        if (g.texture != page)
          continue;
        const Cap &cap = caps[next_cap++];
        if (g.button == kFeignDeath && cap.Empty())
          continue;
        Box cell = {float(g.x0 * kScale), float(g.y0 * kScale), float(g.x1 * kScale), float(g.y1 * kScale)};
        if (g.erase == kDisc)
        {
          // The splash around the disc shaped like the key near it: the disc
          // becomes the key's outline and its dark rim a thin frame around
          // the key, the spatters further out stay as they were.
          float r = std::min(cell.W(), cell.H()) * 0.5f;
          SquareAround(canvas, cell.Cx(), cell.Cy(), r);
          // The key over the whole disc and a little of its rim.
          float half = r * 1.04f;
          cell = {cell.Cx() - half, cell.Cy() - half, cell.Cx() + half, cell.Cy() + half};
        }
        else if (g.erase == kBright)
        {
          // The light texels and a texel around them.
          int x0 = int(cell.x0), y0 = int(cell.y0), w = int(cell.W()), h = int(cell.H());
          std::vector<uint8_t> light(size_t(w) * h);
          for (int y = 0; y < h; ++y)
          {
            for (int x = 0; x < w; ++x)
            {
              const float *p = &canvas.px[(size_t(y0 + y) * canvas.w + x0 + x) * 4];
              light[size_t(y) * w + x] = p[3] > 0.3f && std::max({p[0], p[1], p[2]}) > 0.45f;
            }
          }
          for (int y = 0; y < h; ++y)
          {
            for (int x = 0; x < w; ++x)
            {
              bool lit = false;
              for (int dy = -kScale; dy <= kScale && !lit; ++dy)
                for (int dx = -kScale; dx <= kScale && !lit; ++dx)
                  lit = x + dx >= 0 && y + dy >= 0 && x + dx < w && y + dy < h && light[size_t(y + dy) * w + x + dx];
              if (lit)
                canvas.Erase(x0 + x, y0 + y, 1.0f);
            }
          }
          cell = cell.Inset(float(kScale), float(kScale), float(kScale), float(kScale));
        }
        else
        {
          for (int y = int(cell.y0); y < int(cell.y1); ++y)
            for (int x = int(cell.x0); x < int(cell.x1); ++x)
              canvas.Erase(x, y, 1.0f);
          // A texel of room around the key.
          cell = cell.Inset(float(kScale), float(kScale), float(kScale), float(kScale));
        }
        float side = float(g.size * kScale);
        if (!side && page >= kButtonA && g.erase != kDisc)
        {
          // A texture of one button: the key as large as the button's longer
          // side, at most the size of a face button there (a narrow trigger
          // gets a key as large as the others).
          side = std::min(std::max(cell.W(), cell.H()), std::min(width, height) * 0.62f);
        }
        if (side && cap.kind != Cap::kCluster)
        {
          float half = side * 0.5f;
          cell = {cell.Cx() - half, cell.Cy() - half, cell.Cx() + half, cell.Cy() + half};
        }
        DrawCap(canvas, text, cap, cell);
      }
      rgba.resize(size_t(width) * height * 4);
      for (size_t i = 0; i < rgba.size(); ++i)
        rgba[i] = uint8_t(std::clamp(canvas.px[i], 0.0f, 1.0f) * 255.0f + 0.5f);
      if (dump)
        WriteDump(std::string(t.name) + "_keys", canvas.px.data(), canvas.w, canvas.h);
      std::vector<std::pair<uint32_t, uint32_t>> dims{{width, height}};
      while (dims.back().first > 1 || dims.back().second > 1)
      {
        const std::vector<uint8_t> &src = levels.back();
        auto [sw, sh] = dims.back();
        uint32_t dw = std::max(sw / 2, 1u), dh = std::max(sh / 2, 1u);
        std::vector<uint8_t> dst(size_t(dw) * dh * 4);
        for (uint32_t y = 0; y < dh; ++y)
        {
          for (uint32_t x = 0; x < dw; ++x)
          {
            // Premultiplied average of the four texels.
            float acc[4] = {};
            for (uint32_t k = 0; k < 4; ++k)
            {
              uint32_t sx = std::min(x * 2 + k % 2, sw - 1), sy = std::min(y * 2 + k / 2, sh - 1);
              const uint8_t *p = &src[(size_t(sy) * sw + sx) * 4];
              float a = p[3] / 255.0f;
              acc[0] += p[0] * a;
              acc[1] += p[1] * a;
              acc[2] += p[2] * a;
              acc[3] += a;
            }
            uint8_t *o = &dst[(size_t(y) * dw + x) * 4];
            for (uint32_t c = 0; c < 3; ++c)
            {
              o[c] = acc[3] > 0.0f ? uint8_t(std::min(acc[c] / acc[3], 255.0f) + 0.5f) : 0;
            }
            o[3] = uint8_t(acc[3] / 4.0f * 255.0f + 0.5f);
          }
        }
        levels.push_back(std::move(dst));
        dims.push_back({dw, dh});
      }

      REXLOG_INFO("keyboard_prompts: {} drawn with keys", t.name);
      return std::shared_ptr<const Picture>(std::move(picture));
    };
    if (!background)
      return store(keys, draw(guest_data));
    task_key = keys;
    task = std::async(std::launch::async,
                      [draw = std::move(draw), data = std::vector<uint8_t>(guest_data, guest_data + texture.bytes)] {
                        return draw(data.data());
                      });
    return {};
  }

  std::vector<uint8_t> BuildKeyGlyph(std::string_view key, int width, int height)
  {
    Canvas canvas(width, height);
    TextRenderer text;
    constexpr float inset = 2.0f;
    const Box cap{inset, inset, float(width) - inset, float(height) - inset};
    DrawFace(canvas, text, CapForKey(key), DrawKeycap(canvas, cap), cap.H());
    DrawReflection(canvas, cap);
    std::vector<uint8_t> rgba(canvas.px.size());
    std::transform(canvas.px.begin(), canvas.px.end(), rgba.begin(),
                   [](float v) { return uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); });
    return rgba;
  }

  std::vector<uint8_t> LoadGamepadBGlyph(uint32_t &size)
  {
    size = 0;
    const auto *runtime = rex::Runtime::instance();
    if (!runtime)
      return {};
    const Texture &texture = kTextures[kButtonB];
    const auto path = runtime->game_data_root() / "AO3Game" / "CookedXenon" / "AO3FrontEnd.xxx";
    const auto mip = ao2::cyrillic::ReadTextureMip(path, "B_button_png", texture.bytes);
    if (mip.empty() || XXH3_64bits(mip.data(), mip.size()) != texture.hash)
    {
      REXLOG_WARN("keyboard_prompts: cannot load the original B glyph from AO3FrontEnd.xxx");
      return {};
    }
    const auto pixels = DecodeDxt5(mip.data(), int(texture.width), int(texture.height));
    // The menu texture has a dark matte around the disc. Clip that matte
    // with an antialiased circle for the standalone overlay.
    constexpr uint32_t kX = 12, kY = 14, kSide = 42;
    constexpr float kCenter = kSide * 0.5f;
    constexpr float kRadius = 19.5f;
    std::vector<uint8_t> rgba(kSide * kSide * 4);
    for (uint32_t y = 0; y < kSide; ++y)
    {
      const auto *row = pixels.data() + ((kY + y) * texture.width + kX) * 4;
      auto *out = rgba.data() + y * kSide * 4;
      std::transform(row, row + kSide * 4, out,
                     [](float v) { return uint8_t(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); });
      for (uint32_t x = 0; x < kSide; ++x)
      {
        const float distance = std::hypot(float(x) + 0.5f - kCenter, float(y) + 0.5f - kCenter);
        const float coverage = std::clamp(kRadius + 0.5f - distance, 0.0f, 1.0f);
        out[x * 4 + 3] = uint8_t(out[x * 4 + 3] * coverage + 0.5f);
      }
    }
    size = kSide;
    return rgba;
  }
} // namespace ao2::prompts

extern "C" REX_FUNC(__imp__sub_82401558);
extern "C" REX_FUNC(sub_82401558)
{
  using namespace ao2::prompts;
  // TU3: the HUD has chosen its default icon. r30 is the selected
  // context action; its FName at +16 also selects the stock overrides.
  if (ctx.lr == 0x8247F670 && ctx.r30.u32 && HudUsesKeyboard(base, ctx.r25.u32))
  {
    auto action = ao2::ue3::Name(base, ao2::guest::LoadU32(base, ctx.r30.u32 + 16));
    char glyph = 0;
    if ((action == "Vault" || action == "Vaulting") && InstallHudGlyph(base, 0x1e, 40))
      glyph = 0x1e;
    else if (action == "TieGuard" || action == "TieDown" || action == "HostageLock_AdvancedLock_DownAndTie")
    {
      if (InstallHudGlyph(base, 0x1d, 72))
        glyph = 0x1d;
    }
    if (glyph)
    {
      uint32_t chars = ao2::guest::ScratchStack(ctx) + 256;
      base[chars] = glyph;
      base[chars + 1] = 0;
      ctx.r4.u64 = chars;
    }
  }
  // FeignDeath_Start builds "_+`" (LB + RB). Substitute one character
  // only for the keyboard player, keeping the same HUD font for the draw.
  if (ctx.lr == 0x8247FB4C && ao2::actionkeys::FeignDeathAvailable() && HudUsesKeyboard(base, ctx.r25.u32) &&
      !FirstToken(kBinds[kFeignDeath].cvar).empty() && InstallHudGlyph(base, kFeignDeathLabel[0], kFeignDeathX))
  {
    uint32_t chars = ao2::guest::ScratchStack(ctx) + 256;
    std::memcpy(base + chars, kFeignDeathLabel, sizeof(kFeignDeathLabel));
    ctx.r4.u64 = chars;
  }
  __imp__sub_82401558(ctx, base);
}


namespace
{
  const char *LoadingBind(std::string_view hint, std::string_view glyph)
  {
    if (glyph == "A")
    {
      if (hint == "Hint1_Description")
        return "ao2_key_roll";
      if (hint == "Hint2_Description" || hint == "Hint3_Description")
        return "ao2_key_sprint";
      return "ao2_key_action";
    }
    if (glyph == "B") return "keybind_b";
    if (glyph == "Y") return "keybind_y";
    if (glyph == "LT") return "keybind_left_trigger";
    if (glyph == "LeftClick") return "keybind_lstick_press";
    if (glyph == "RightClick") return "keybind_rstick_press";
    if (glyph == "Up") return "keybind_dpad_up";
    if (glyph == "Right") return "keybind_dpad_right";
    if (glyph == "Down") return "keybind_dpad_down";
    if (glyph == "Left") return "keybind_dpad_left";
    return nullptr;
  }

  std::string HintKeys(std::string_view hint, std::string_view glyphs)
  {
    std::string keys;
    while (!glyphs.empty())
    {
      const size_t space = glyphs.find(' ');
      const char *bind = LoadingBind(hint, glyphs.substr(0, space));
      const std::string key = bind ? ao2::prompts::FirstToken(bind) : std::string{};
      if (key.empty())
        return {};
      if (!keys.empty())
        keys += " / ";
      keys += key;
      glyphs.remove_prefix(space == glyphs.npos ? glyphs.size() : space + 1);
    }
    return keys;
  }
}

// Localize returns an owned ANSI FString. In loading tips an A glyph can
// mean cover, sprint or interact, and its atlas can still have menu bindings.
extern "C" REX_FUNC(__imp__sub_827072D0);
extern "C" REX_FUNC(sub_827072D0)
{
  const uint32_t section = ctx.r4.u32, key = ctx.r5.u32;
  const char *hint = key ? reinterpret_cast<const char *>(base + key) : "";
  const bool vault = std::strcmp(hint, "Vault") == 0;
  const bool loading = section && std::strcmp(reinterpret_cast<const char *>(base + section), "LoadingScreenHints") == 0;
  __imp__sub_827072D0(ctx, base);
  if ((!vault && !loading) || !ctx.r3.u32 || !REXCVAR_GET(ao2_keyboard_prompts) || !ao2::prompts::KeyboardInputActive())
    return;
  uint32_t result = ctx.r3.u32;
  uint32_t addr = ao2::guest::LoadU32(base, result);
  uint32_t length = ao2::guest::LoadU32(base, result + 4);
  if (!addr || length < 2 || length > 4096) return;
  char *data = reinterpret_cast<char *>(base + addr);
  std::string line(data, length - 1);
  constexpr std::string_view open = "<Fonts:00_fonts.Xbox360_18pt>", close = "<Fonts:/>";
  for (size_t at = 0; (at = line.find(open, at)) != line.npos;)
  {
    size_t end = line.find(close, at + open.size());
    if (end == line.npos)
      break;
    const std::string_view glyphs = std::string_view(line).substr(at + open.size(), end - at - open.size());
    const std::string bind = loading ? HintKeys(hint, glyphs) :
                             glyphs == "A" ? ao2::prompts::FirstToken("ao2_key_roll") : std::string{};
    const size_t span = end + close.size() - at;
    if (!bind.empty() && line.size() - span + bind.size() < length)
    {
      line.replace(at, span, bind);
      at += bind.size();
    }
    else
    {
      at += span;
    }
  }
  if (line.size() != length - 1)
  {
    std::memcpy(data, line.c_str(), line.size() + 1);
    ao2::guest::StoreU32(base, result + 4, uint32_t(line.size() + 1));
  }
}
