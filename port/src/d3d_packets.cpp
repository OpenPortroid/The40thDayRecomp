// register) and the values. Four writers, all called by the commit (sub_82EBE430
//   sub_82EC4918  any registers, one dword per bit (r5 = first register, r6 = values)
//   sub_82EC4CB0  shader float constants, 16 dwords per bit, the values
//   sub_82EC49D8  16 bytes per bit from device +10272 (registers 9096...),
//   sub_82EC4B58  fetch constants, 6 dwords per bit from device +1152
// the space, +56 the end before a preamble needs sub_82EC0278 (which makes
// sub_82EC42D0 (it writes what fits, kicks the buffer and the rest) as in
// The indexed draw that calls them (sub_82EBE430) is native too: it hands
// setup it calls (sub_82EC5AD8: hundreds of branches, ~1% of the thread
extern "C" REX_FUNC(sub_82EC42D0);
extern "C" REX_FUNC(sub_82EC0278);
  // sub_82EC42D0(device, write pointer, register, values - 4, count, per bit): the write pointer after.
    sub_82EC42D0(ctx, base);
    sub_82EC0278(ctx, base);
  // sub_82EC4918
  // sub_82EC4CB0
  // sub_82EC49D8
  // sub_82EC4B58
  // +32 registers; +40 the +16 bits sub_82EC4580 handles.
extern "C" REX_FUNC(sub_82EC4CB0);
extern "C" REX_FUNC(sub_82EC4918);
extern "C" REX_FUNC(sub_82EC49D8);
extern "C" REX_FUNC(sub_82EC4B58);
extern "C" REX_FUNC(sub_82EC5AD8);
extern "C" REX_FUNC(sub_82EC4580);
extern "C" REX_FUNC(sub_82EBFD20);
  // sub_82EBE430 (r3 = device, r4 = primitive type, r5 = base index, r6 =
  // (sub_82EC5AD8, sub_82EC4580) stays recompiled.
      Write(ctx, base, sub_82EC4CB0, dev, m, 0x4000, dev + 1920);
      Write(ctx, base, sub_82EC4CB0, dev, m, 0x4400, dev + 6016);
        m = CallMask(ctx, base, sub_82EC5AD8, dev, m);
        m = CallMask(ctx, base, sub_82EC4580, dev, m);
        Write(ctx, base, sub_82EC4918, dev, m << 52, 0x2200, dev + 10548);
        Write(ctx, base, sub_82EC4918, dev, (m << 47) & 0xF800000000000000ull, 0x2180, dev + 10528);
        Write(ctx, base, sub_82EC4918, dev, (m << 6) & 0xFFFF000000000000ull, 0x2000, dev + 10368);
        Write(ctx, base, sub_82EC4918, dev, (m << 22) & 0xFFFFF80000000000ull, 0x2100, dev + 10444);
        sub_82EC4B58(ctx, base);
        Write(ctx, base, sub_82EC4918, dev, (m << 9) & 0xFFFFF80000000000ull, 0x2280, dev + 10596);
        Write(ctx, base, sub_82EC4918, dev, (m << 26) & 0xFFFFFFFFFC000000ull, 0x2300, dev + 10680);
        Write(ctx, base, sub_82EC4918, dev, (m << 18) & 0xFF00000000000000ull, 0x2380, dev + 10832);
        sub_82EC49D8(ctx, base);
        Write(ctx, base, sub_82EC4918, dev, 0xFFFFFFFFFF000000ull, 0x4900, dev + 10112);
        sub_82EBFD20(ctx, base);
extern "C" REX_FUNC(__imp__sub_82EBE430);
extern "C" REX_FUNC(sub_82EBE430)
    VerifyDraw(ctx, base, __imp__sub_82EBE430);
    __imp__sub_82EBE430(ctx, base);
AO2_D3D_PACKETS(82EC4918, Registers, Bits(ctx) * 8)
AO2_D3D_PACKETS(82EC4CB0, FloatConstants, Bits(ctx) * 80)
AO2_D3D_PACKETS(82EC49D8, Preamble16, 52 + Bits(ctx) * 24)
AO2_D3D_PACKETS(82EC4B58, FetchConstants, 16 + Bits(ctx) * 32)
