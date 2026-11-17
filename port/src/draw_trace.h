// draw_trace.h - What a render-only frame of ao2_decouple changes (draw_trace.cpp).
#pragma once

#include <cstdint>

namespace ao2::draw_trace
{
  // Around each extra draw (decouple.cpp DrawOnly), game thread. Nothing
  // unless ao2_decouple_trace is on.
  void Before(const uint8_t *base);
  void After(const uint8_t *base);
} // namespace ao2::draw_trace
