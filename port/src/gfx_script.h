  constexpr uint32_t kValueSize = 16;

  struct Value
  {
    uint32_t type = kTypeUndefined;
    bool b = false;
    double n = 0.0;
    std::string s;
  };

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

      uint32_t text = scratch.String(path);
      uint32_t fn = LoadU32(base, LoadU32(base, view) + kSetVariable);
      return ao2::guest::Call(ctx, base, fn, scratch.stack, view, text, value, 0) != 0;
    }

  // Sets the number at an ActionScript path (SV_Normal).
    Scratch scratch(ctx, base);
    uint32_t value = scratch.Alloc(kValueSize);
    uint64_t bits = std::bit_cast<uint64_t>(n);
    StoreU32(base, value, kTypeNumber);
    StoreU32(base, value + 8, uint32_t(bits >> 32));
    StoreU32(base, value + 12, uint32_t(bits));
    Scratch scratch(ctx, base);
    uint32_t value = scratch.Alloc(kValueSize);
  }

    Scratch scratch(ctx, base);
    uint32_t value = scratch.Alloc(kValueSize);
  // An ActionScript argument: a number, or a string when `text` is set.
  struct Arg
  {
    int32_t n = 0;
    const char *text = nullptr;
    Arg(int32_t v) : n(v) {}
    Arg(const char *s) : text(s) {}
  };

  // Calls an ActionScript method with up to four arguments.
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
    ctx = saved;
    return ok ? ReadValue(base, result) : Value{};
  }

  {
    using ao2::guest::LoadU32;
    using ao2::guest::StoreU32;
    Scratch scratch(ctx, base);
    uint32_t result = scratch.Alloc(kValueSize);
  {
    Value v = GetVariable(ctx, base, view, path);
    return v.type == kTypeNumber ? v.n : otherwise;
  }
