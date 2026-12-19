/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

// Disable warnings about unused parameters for kernel functions
#pragma GCC diagnostic ignored "-Wunused-parameter"

#include <rex/kernel/xam/private.h>
#include <rex/kernel/xboxkrnl/error.h>
#include <rex/logging.h>
#include <rex/hook.h>
#include <rex/types.h>
#include <rex/system/kernel_state.h>
#include <rex/system/flags.h>
#include <cstring>
#include <rex/system/xevent.h>
#include <rex/system/xio.h>
#include <rex/system/xthread.h>
#include <rex/system/xtypes.h>

namespace rex {
namespace kernel {
namespace xam {
using namespace rex::system;
using namespace rex::system::xam;

u32 XMsgInProcessCall_entry(u32 app, u32 message, u32 arg1, u32 arg2) {
  auto result = REX_KERNEL_STATE()->app_manager()->DispatchMessageSync(app, message, arg1, arg2);
  if (result == X_ERROR_NOT_FOUND) {
    REXKRNL_ERROR("XMsgInProcessCall: app {:08X} undefined", app);
  }
  return result;
}

u32 XMsgSystemProcessCall_entry(u32 app, u32 message, u32 buffer, u32 buffer_length) {
  auto result =
      REX_KERNEL_STATE()->app_manager()->DispatchMessageAsync(app, message, buffer, buffer_length);
  if (result == X_ERROR_NOT_FOUND) {
    REXKRNL_ERROR("XMsgSystemProcessCall: app {:08X} undefined", app);
  }
  return result;
}

struct XMSGSTARTIOREQUEST_UNKNOWNARG {
  be<uint32_t> unk_0;
  be<uint32_t> unk_1;
};

// The title's xnfo selector exposes a packed account record. Campaign
// 823218C4 and MP 82527040 return its address. Optional UTF-16 fields
// (pointers at +2, +8, ... +50) are absent for a local profile.
static X_HRESULT LocalAccountInfo(uint32_t request, uint32_t size, uint32_t overlapped) {
  constexpr uint32_t kAccountSize = 1502;
  auto mem = REX_KERNEL_MEMORY();
  auto writable = [&](uint32_t addr, uint32_t bytes) {
    if (!addr || addr > UINT32_MAX - (bytes - 1)) return false;
    auto heap = mem->LookupHeap(addr);
    return heap && heap->QueryRangeAccess(addr, addr + bytes - 1) == memory::PageAccess::kReadWrite;
  };
  if (size != 40 || !writable(request, size) ||
      (overlapped && !writable(overlapped, sizeof(XAM_OVERLAPPED)))) {
    return X_E_INVALIDARG;
  }

  // sub_82FCE448 / sub_826E4248 build the same XamAlloc-backed header.
  const auto block = memory::load_and_swap<uint32_t>(mem->TranslateVirtual(request));
  auto heap = mem->LookupHeapByType(false, 4096);
  memory::HeapAllocationInfo info{};
  if (!heap || !writable(block, 76) || mem->LookupHeap(block) != heap ||
      !heap->QueryRegionInfo(block, &info) || info.allocation_base != block ||
      info.allocation_size < 11884) {
    return X_E_INVALIDARG;
  }
  auto header = mem->TranslateVirtual<uint8_t*>(block);
  auto field = [&](unsigned offset) { return memory::load_and_swap<uint32_t>(header + offset); };
  if (field(0) != 0x604 || field(8) != 14) return X_HRESULT_FROM_WIN32(50);
  const auto output = field(44);
  auto overlaps = [](uint32_t a, uint32_t n, uint32_t b, uint32_t m) {
    return a < uint64_t(b) + m && b < uint64_t(a) + n;
  };
  auto aliases = [&](uint32_t addr, uint32_t bytes) {
    return overlaps(addr, bytes, block, info.allocation_size) ||
           overlaps(addr, bytes, request, size);
  };
  if (field(24) != block + 7788 || field(28) > field(32) ||
      field(32) > info.allocation_size - 11884 || field(48) != kAccountSize ||
      field(72) != overlapped || !writable(output, kAccountSize) || aliases(output, kAccountSize) ||
      (overlapped && (aliases(overlapped, sizeof(XAM_OVERLAPPED)) ||
                      overlaps(output, kAccountSize, overlapped, sizeof(XAM_OVERLAPPED))))) {
    return X_E_INVALIDARG;
  }

  auto account = mem->TranslateVirtual<uint8_t*>(output);
  std::memset(account, 0, kAccountSize);
  const uint32_t country = REXCVAR_GET(user_country);
  account[56] = country < 111 ? static_cast<uint8_t>(country) : 0;
  // A negative submission leaves ownership with the guest. On success
  // release before signalling, since the callback may re-enter XAM.
  mem->SystemHeapFree(block);
  REXKRNL_DEBUG("XLIVEBASE xnfo: local account returned, country={}", account[56]);
  return X_E_SUCCESS;
}

X_HRESULT xeXMsgStartIORequestEx(uint32_t app, uint32_t message, uint32_t overlapped_ptr,
                                 uint32_t buffer_ptr, uint32_t buffer_length,
                                 XMSGSTARTIOREQUEST_UNKNOWNARG* unknown) {
  X_HRESULT result;
  if (app == 0xFC && message == 0x0005000E) {
    result = LocalAccountInfo(buffer_ptr, buffer_length, overlapped_ptr);
    if (result != X_E_SUCCESS) return result;
  } else {
    result = REX_KERNEL_STATE()->app_manager()->DispatchMessageAsync(app, message, buffer_ptr,
                                                                     buffer_length);
  }
  if (result == X_E_NOTFOUND) {
    REXKRNL_ERROR("XMsgStartIORequestEx: app {:08X} undefined", app);
    result = X_E_INVALIDARG;
    XThread::SetLastError(X_ERROR_NOT_FOUND);
  }
  if (overlapped_ptr) {
    REX_KERNEL_STATE()->CompleteOverlappedImmediate(overlapped_ptr, result);
    result = X_ERROR_IO_PENDING;
  }
  if (result == X_ERROR_SUCCESS || result == X_ERROR_IO_PENDING) {
    XThread::SetLastError(0);
  }
  return result;
}

u32 XMsgStartIORequestEx_entry(u32 app, u32 message, ppc_ptr_t<XAM_OVERLAPPED> overlapped_ptr,
                               u32 buffer_ptr, u32 buffer_length,
                               ppc_ptr_t<XMSGSTARTIOREQUEST_UNKNOWNARG> unknown_ptr) {
  return xeXMsgStartIORequestEx(app, message, overlapped_ptr.guest_address(), buffer_ptr,
                                buffer_length, unknown_ptr);
}

u32 XMsgStartIORequest_entry(u32 app, u32 message, ppc_ptr_t<XAM_OVERLAPPED> overlapped_ptr,
                             u32 buffer_ptr, u32 buffer_length) {
  return xeXMsgStartIORequestEx(app, message, overlapped_ptr.guest_address(), buffer_ptr,
                                buffer_length, nullptr);
}

u32 XMsgCancelIORequest_entry(ppc_ptr_t<XAM_OVERLAPPED> overlapped_ptr, u32 wait) {
  X_HANDLE event_handle = XOverlappedGetEvent(overlapped_ptr);
  if (event_handle && wait) {
    auto ev = REX_KERNEL_OBJECTS()->LookupObject<XEvent>(event_handle);
    if (ev) {
      ev->Wait(0, 0, true, nullptr);
    }
  }

  return 0;
}

u32 XMsgCompleteIORequest_entry(ppc_ptr_t<XAM_OVERLAPPED> overlapped_ptr, u32 result,
                                u32 extended_error, u32 length) {
  REX_KERNEL_STATE()->CompleteOverlappedImmediateEx(overlapped_ptr.guest_address(), result,
                                                    extended_error, length);
  return X_ERROR_SUCCESS;
}

u32 XamGetOverlappedResult_entry(ppc_ptr_t<XAM_OVERLAPPED> overlapped_ptr, mapped_u32 length_ptr,
                                 u32 unknown) {
  uint32_t result;
  if (overlapped_ptr->result != X_ERROR_IO_PENDING) {
    result = overlapped_ptr->result;
  } else if (!overlapped_ptr->event) {
    result = X_ERROR_IO_INCOMPLETE;
  } else {
    auto ev = REX_KERNEL_OBJECTS()->LookupObject<XEvent>(overlapped_ptr->event);
    result = ev->Wait(3, 1, 0, nullptr);
    if (XSUCCEEDED(result)) {
      result = overlapped_ptr->result;
    } else {
      result = xboxkrnl::xeRtlNtStatusToDosError(result);
    }
  }
  if (XSUCCEEDED(result) && length_ptr) {
    *length_ptr = overlapped_ptr->length;
  }
  return result;
}

}  // namespace xam
}  // namespace kernel
}  // namespace rex

REX_EXPORT(__imp__XMsgInProcessCall, rex::kernel::xam::XMsgInProcessCall_entry)
REX_EXPORT(__imp__XMsgSystemProcessCall, rex::kernel::xam::XMsgSystemProcessCall_entry)
REX_EXPORT(__imp__XMsgStartIORequestEx, rex::kernel::xam::XMsgStartIORequestEx_entry)
REX_EXPORT(__imp__XMsgStartIORequest, rex::kernel::xam::XMsgStartIORequest_entry)
REX_EXPORT(__imp__XMsgCancelIORequest, rex::kernel::xam::XMsgCancelIORequest_entry)
REX_EXPORT(__imp__XMsgCompleteIORequest, rex::kernel::xam::XMsgCompleteIORequest_entry)
REX_EXPORT(__imp__XamGetOverlappedResult, rex::kernel::xam::XamGetOverlappedResult_entry)

REX_EXPORT_STUB(__imp__XMsgAcquireAsyncMessageFromOverlapped);
REX_EXPORT_STUB(__imp__XMsgProcessRequest);
REX_EXPORT_STUB(__imp__XMsgReleaseAsyncMessageToOverlapped);
