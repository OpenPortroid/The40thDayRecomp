// gfx_script.h - Reading and driving a Scaleform GFx 2.x movie's ActionScript
// from the host (menu_mouse.cpp, menu_settings.cpp).
//
// GFxMovie vtable: SetVariable(path, const GFxValue &, SetVarType) +44,
// GetVariable(GFxValue *, path) +48, Invoke(path, GFxValue *result, format,
// ...) +68. GFxValue: Type +0, value +8 (bool byte, double, const char *); 16
// bytes. GFx 2.x values have no objects: an object reads as its string.
// Every call runs guest code: the game thread only.
#pragma once

#include "guest_call.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <string>

#include <rex/ppc.h>

namespace ao2::gfx
{
  constexpr uint32_t kSetVariable = 44;
  constexpr uint32_t kGetVariable = 48;
  constexpr uint32_t kInvoke = 68;
  constexpr uint32_t kValueSize = 16;
  constexpr uint32_t kTypeUndefined = 0, kTypeNull = 1, kTypeBool = 2, kTypeNumber = 3, kTypeString = 4, kConvert = 0x10;

  struct Value
  {
    uint32_t type = kTypeUndefined;
    bool b = false;
    double n = 0.0;
    std::string s;
  };

  inline Value ReadValue(const uint8_t *base, uint32_t v)
  {
    using ao2::guest::LoadU32;
    Value out;
    out.type = LoadU32(base, v) & ~kConvert;
    if (out.type == kTypeBool)
    {
      out.b = base[v + 8] != 0;
    }
    else if (out.type == kTypeNumber)
    {
      uint64_t bits = (uint64_t(LoadU32(base, v + 8)) << 32) | LoadU32(base, v + 12);
      out.n = std::bit_cast<double>(bits);
    }
    else if (out.type == kTypeString)
    {
      uint32_t p = LoadU32(base, v + 8);
      for (uint32_t i = 0; p && i < 256 && base[p + i]; ++i)
      {
        out.s += char(base[p + i]);
      }
    }
    return out;
  }

  inline std::string Describe(const Value &v)
  {
    switch (v.type)
    {
    case kTypeBool:
      return v.b ? "true" : "false";
    case kTypeNumber:
      return std::to_string(v.n);
    case kTypeString:
      return "\"" + v.s + "\"";
    default:
      return "type " + std::to_string(v.type);
    }
  }

  // Guest scratch memory for a call: strings and values above the callee's stack.
  struct Scratch
  {
    uint8_t *base;
    uint32_t stack, next;
    Scratch(PPCContext &ctx, uint8_t *b) : base(b), stack(ao2::guest::ScratchStack(ctx)), next(stack + 256) {}
    uint32_t Alloc(uint32_t size)
    {
      uint32_t at = next;
      next += (size + 15) & ~15u;
      std::memset(base + at, 0, size);
      return at;
    }
    uint32_t String(const std::string &s)
    {
      uint32_t at = Alloc(uint32_t(s.size()) + 1);
      std::memcpy(base + at, s.data(), s.size());
      return at;
    }
  };

  // The value at an ActionScript path, converted to `as` (0 = as it is).
  inline Value GetVariable(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &path, uint32_t as = 0)
  {
    using ao2::guest::LoadU32;
    using ao2::guest::StoreU32;
    Scratch scratch(ctx, base);
    uint32_t value = scratch.Alloc(kValueSize);
    StoreU32(base, value, as ? as | kConvert : 0);
    uint32_t text = scratch.String(path);
    uint32_t fn = LoadU32(base, LoadU32(base, view) + kGetVariable);
    if (!ao2::guest::Call(ctx, base, fn, scratch.stack, view, value, text))
    {
      return Value{};
    }
    return ReadValue(base, value);
  }

  namespace detail
  {
    inline bool Set(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &path, Scratch &scratch,
                    uint32_t value)
    {
      using ao2::guest::LoadU32;
      uint32_t text = scratch.String(path);
      uint32_t fn = LoadU32(base, LoadU32(base, view) + kSetVariable);
      return ao2::guest::Call(ctx, base, fn, scratch.stack, view, text, value, 0) != 0;
    }
  } // namespace detail

  // Sets the number at an ActionScript path (SV_Normal).
  inline bool SetNumber(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &path, double n)
  {
    using ao2::guest::StoreU32;
    Scratch scratch(ctx, base);
    uint32_t value = scratch.Alloc(kValueSize);
    uint64_t bits = std::bit_cast<uint64_t>(n);
    StoreU32(base, value, kTypeNumber);
    StoreU32(base, value + 8, uint32_t(bits >> 32));
    StoreU32(base, value + 12, uint32_t(bits));
    return detail::Set(ctx, base, view, path, scratch, value);
  }

  inline bool SetBool(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &path, bool b)
  {
    using ao2::guest::StoreU32;
    Scratch scratch(ctx, base);
    uint32_t value = scratch.Alloc(kValueSize);
    StoreU32(base, value, kTypeBool);
    base[value + 8] = b ? 1 : 0;
    return detail::Set(ctx, base, view, path, scratch, value);
  }

  // Sets the string at an ActionScript path (SV_Normal). The text goes in the
  // way the game's own strings do: a byte a character, CP1251 on the Latin-1
  // slots (ao2::lang::GameText).
  inline bool SetString(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &path, const std::string &s)
  {
    using ao2::guest::StoreU32;
    Scratch scratch(ctx, base);
    uint32_t value = scratch.Alloc(kValueSize);
    StoreU32(base, value, kTypeString);
    StoreU32(base, value + 8, scratch.String(s));
    return detail::Set(ctx, base, view, path, scratch, value);
  }

  // An ActionScript argument: a number, or a string when `text` is set.
  struct Arg
  {
    int32_t n = 0;
    const char *text = nullptr;
    Arg(int32_t v) : n(v) {}
    Arg(const char *s) : text(s) {}
  };

  // Calls an ActionScript method with up to four arguments.
  inline Value Invoke(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &path,
                      std::initializer_list<Arg> args)
  {
    using ao2::guest::LoadU32;
    Scratch scratch(ctx, base);
    uint32_t result = scratch.Alloc(kValueSize);
    std::string format;
    for (const Arg &a : args)
    {
      format += format.empty() ? "" : " ";
      format += a.text ? "%s" : "%d";
    }
    uint32_t text = scratch.String(path);
    uint32_t fmt = scratch.String(format);
    uint32_t fn = LoadU32(base, LoadU32(base, view) + kInvoke);
    // The variable arguments: r7 on.
    uint64_t values[4] = {};
    size_t i = 0;
    for (const Arg &a : args)
    {
      if (i < std::size(values))
      {
        values[i++] = a.text ? scratch.String(a.text) : uint64_t(int64_t(a.n));
      }
    }
    // r7 goes through Call (it sets r3..r7: one set here first was zeroed,
    // every Invoke's first argument lost - the exit item's duplicate, the
    // mouse's setState).
    PPCContext saved = ctx;
    PPCRegister *regs[] = {&ctx.r8, &ctx.r9, &ctx.r10};
    for (size_t r = 0; r < std::size(regs); ++r)
    {
      regs[r]->u64 = values[r + 1];
    }
    bool ok = ao2::guest::Call(ctx, base, fn, scratch.stack, view, text, result, fmt, values[0]) != 0;
    ctx = saved;
    return ok ? ReadValue(base, result) : Value{};
  }

  // Calls an ActionScript method with any number of arguments: the movie's
  // Invoke(path, GFxValue *result, const GFxValue *args, count) (vtable +72;
  // the printf one passes at most four, from registers, so createTextField's
  // six never arrived).
  constexpr uint32_t kInvokeArray = 72;
  inline Value InvokeN(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &path,
                       std::initializer_list<Arg> args)
  {
    using ao2::guest::LoadU32;
    using ao2::guest::StoreU32;
    Scratch scratch(ctx, base);
    uint32_t result = scratch.Alloc(kValueSize);
    uint32_t count = uint32_t(args.size());
    uint32_t values = scratch.Alloc(kValueSize * std::max(count, 1u));
    uint32_t i = 0;
    for (const Arg &a : args)
    {
      uint32_t v = values + i++ * kValueSize;
      if (a.text)
      {
        StoreU32(base, v, kTypeString);
        StoreU32(base, v + 8, scratch.String(a.text));
      }
      else
      {
        uint64_t bits = std::bit_cast<uint64_t>(double(a.n));
        StoreU32(base, v, kTypeNumber);
        StoreU32(base, v + 8, uint32_t(bits >> 32));
        StoreU32(base, v + 12, uint32_t(bits));
      }
    }
    uint32_t text = scratch.String(path);
    uint32_t fn = LoadU32(base, LoadU32(base, view) + kInvokeArray);
    // The count goes through Call (it sets r7 itself: one set here first was
    // zeroed, every InvokeN got no arguments).
    bool ok = ao2::guest::Call(ctx, base, fn, scratch.stack, view, text, result, values, count) != 0;
    return ok ? ReadValue(base, result) : Value{};
  }

  inline bool IsTrue(const Value &v) { return v.type == kTypeBool && v.b; }

  inline double Number(PPCContext &ctx, uint8_t *base, uint32_t view, const std::string &path, double otherwise = -1.0)
  {
    Value v = GetVariable(ctx, base, view, path);
    return v.type == kTypeNumber ? v.n : otherwise;
  }
} // namespace ao2::gfx
