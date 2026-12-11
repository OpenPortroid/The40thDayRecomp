#pragma once

#include <cstdint>

namespace ao2::gpu
{
  class ShaderCache;

  void FinishShaderPrewarm(ShaderCache &shaders, uint32_t total, void *owner, bool multiplayer);
}
