#pragma once

#include <cstdint>
#include <cstring>

namespace ao2::checkpoints
{
  // sub_82DDD580 reads flags at +552, copies two ANSI strings with
  // strncpy(..., 63), then visits the TArray of actor pointers at +472.
  template <typename Load, typename Readable>
  const char *TransitionError(const uint8_t *base, uint32_t actor, Load load, Readable readable)
  {
    if (!readable(base, actor, 556))
      return "unreadable checkpoint";
    for (uint32_t field = actor + 528; field <= actor + 540; field += 12)
    {
      const uint32_t count = load(base, field + 4);
      if (!count)
        continue; // the guest substitutes its own empty string
      const uint32_t data = load(base, field);
      const uint32_t capacity = load(base, field + 8);
      const uint32_t bytes = count < 63 ? count : 63;
      if (capacity > INT32_MAX || count > capacity || !readable(base, data, bytes) ||
          (count < 63 && !std::memchr(base + data, 0, count)))
        return field == actor + 528 ? "invalid map name" : "invalid checkpoint name";
    }
    const uint32_t count = load(base, actor + 476);
    const uint32_t capacity = load(base, actor + 480);
    if (count && (capacity > INT32_MAX || count > capacity || count > UINT32_MAX / 4 ||
                  !readable(base, load(base, actor + 472), count * 4)))
      return "invalid actor array";
    return nullptr;
  }
} // namespace ao2::checkpoints
