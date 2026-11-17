// guest_locks.cpp - Guest critical sections spin before they sleep.
//
// RtlEnterCriticalSection (the runtime's, rexruntime.dll) spins only as long
// as the section's own spin count asks, and the game's sections have none:
// a thread finding one taken goes straight to a kernel wait, and the owner's
// RtlLeaveCriticalSection wakes it with an event. GMalloc's lock is taken by
// the game thread and the rendering thread thousands of times a frame and
// held for a few hundred nanoseconds; the sleep and the wake-up (two system
// calls and a reschedule) took ~2% of the rendering thread at the start of
// 01_00, and the owner paid for the SetEvent.
//
// The import is replaced here: a section that is free, or soon free, is
// taken by the same compare-and-swap of its lock count (-1 -> 0) the runtime
// uses; a recursive enter, or a section still taken after the spin, goes to
// the runtime's own function, which also counts the waiter so the leave
// wakes it. RtlLeaveCriticalSection is unchanged.
#include <windows.h>

#include <immintrin.h>

#include <rex/cvar.h>
#include <rex/ppc.h>

REXCVAR_DEFINE_INT32(ao2_guest_lock_spins, 1000, "Gameplay",
                     "Guest critical sections: tries (with a pause between) before a thread waits for one in the "
                     "kernel (0 = the runtime's own spin count only)");

namespace
{
  // X_RTL_CRITICAL_SECTION (the runtime's xboxkrnl_rtl.cpp).
  constexpr uint32_t kLockCount = 0x10;     // host-endian int32, -1 when free
  constexpr uint32_t kRecursion = 0x14;     // big-endian
  constexpr uint32_t kOwningThread = 0x18;  // big-endian KTHREAD
  // X_KPCR (r13) +0x100 X_KPRCB, +0 current thread.
  constexpr uint32_t kPcrCurrentThread = 0x100;

  using GuestFunction = void (*)(PPCContext &, uint8_t *);

  GuestFunction RuntimeEnter()
  {
    static const GuestFunction fn = reinterpret_cast<GuestFunction>(
        GetProcAddress(GetModuleHandleW(L"rexruntime.dll"), "__imp__RtlEnterCriticalSection"));
    return fn;
  }

  // Guest address -> host (the 0xE0000000 physical range lies 4 KB further).
  uint8_t *Host(uint8_t *base, uint32_t address)
  {
    return base + address + (address >= 0xE0000000u ? 0x1000u : 0u);
  }
  uint32_t LoadBE32(uint8_t *base, uint32_t address)
  {
    return __builtin_bswap32(*reinterpret_cast<const volatile uint32_t *>(Host(base, address)));
  }
  void StoreBE32(uint8_t *base, uint32_t address, uint32_t value)
  {
    *reinterpret_cast<volatile uint32_t *>(Host(base, address)) = __builtin_bswap32(value);
  }
} // namespace

// RtlEnterCriticalSection (r3 = section).
extern "C" REX_FUNC(__imp__RtlEnterCriticalSection)
{
  uint32_t cs = ctx.r3.u32;
  uint32_t thread = LoadBE32(base, ctx.r13.u32 + kPcrCurrentThread);
  int32_t spins = REXCVAR_GET(ao2_guest_lock_spins);
  if (spins > 0 && LoadBE32(base, cs + kOwningThread) != thread)
  {
    auto *lock_count = reinterpret_cast<volatile long *>(Host(base, cs + kLockCount));
    for (int32_t i = 0; i < spins; ++i)
    {
      if (*lock_count == -1 && _InterlockedCompareExchange(lock_count, 0, -1) == -1)
      {
        StoreBE32(base, cs + kOwningThread, thread);
        StoreBE32(base, cs + kRecursion, 1);
        return;
      }
      _mm_pause();
    }
  }
  RuntimeEnter()(ctx, base);
}
