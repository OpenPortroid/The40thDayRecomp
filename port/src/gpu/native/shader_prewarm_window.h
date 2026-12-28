#pragma once

#include <cstdint>

namespace ao2::gpu
{
  class ShaderCache;
  struct ShaderPrewarmCounts;

  void FinishShaderPrewarm(ShaderCache &shaders, const ShaderPrewarmCounts &counts, void *owner);
}
