// keyboard_prompts.h - Keyboard keys instead of controller buttons wherever
// the game shows a button (see keyboard_prompts.cpp).
#pragma once

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace ao2::prompts
{
  // The title screen uses the key name in its text rather than a glyph.
  bool KeyboardInputActive();
  // Renderer, once per frame: keys or the controller's buttons, by what
  // player 1 used last.
  void Tick();
  // Changes whenever the pictures switch between the keys and the
  // controller's buttons; the textures below are then looked at again.
  uint32_t Generation();
  // Split-screen in a level with one player on the keyboard: the keyboard
  // player's and the other's part of the guest back buffer (x0, y0, x1, y1 in
  // 0..1). A replaced button texture is drawn as ours in `keys` and as the
  // guest's own in `pad`. False otherwise (one picture for the whole screen).
  bool SplitRegions(float keys[4], float pad[4]);
  // Whether a texture of this shape can be one with button pictures, keys
  // shown or not.
  bool MayBeButton(uint32_t format, uint32_t width, uint32_t height);
  // Which of the game's textures with button pictures this is (-1 if none,
  // or the controller's buttons are shown): `guest_data` its base level,
  // `size` bytes of it.
  int PictureOf(uint32_t format, uint32_t width, uint32_t height, const uint8_t *guest_data, uint32_t size);
  struct Picture
  {
    uint32_t width, height;
    std::vector<std::vector<uint8_t>> levels; // RGBA8, straight alpha
  };
  // Called on the command thread. In async mode retry next frame if empty.
  std::shared_ptr<const Picture> BuildPicture(int index, const uint8_t *guest_data, bool async);
  // Standalone glyphs, as straight-alpha RGBA8 textures.
  std::vector<uint8_t> BuildKeyGlyph(std::string_view key, int width, int height);
  std::vector<uint8_t> LoadGamepadBGlyph(uint32_t &size);
} // namespace ao2::prompts
