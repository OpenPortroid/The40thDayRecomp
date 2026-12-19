/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2021 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 *
 * @modified    Tom Clay, 2026 - Adapted for ReXGlue runtime
 */

#include <rex/kernel/xam/apps/xlivebase_app.h>
#include <rex/logging.h>
#include <rex/platform.h>

#include <cstring>
#if REX_PLATFORM_WIN32
#include <WinSock2.h>
#include <WS2tcpip.h>
#else
#include <arpa/inet.h>
#endif
#include <map>
#include <mutex>

#include <rex/cvar.h>
#include <rex/thread.h>
#include <rex/system/xenumerator.h>

#include "../xlive_net.h"
#include "../local_contacts.h"

REXCVAR_DEFINE_STRING(net_title_server_ip, "", "Network",
                      "IPv4 of an emulated title (XLSP) server, e.g. an EA server emulator. "
                      "Empty = title services unavailable.");
REXCVAR_DEFINE_UINT32(net_title_server_port, 0, "Network",
                      "Port reported for title (XLSP) services (0 = keep the title default).");

namespace rex {
namespace kernel {
namespace xam {
using namespace rex::system;
using namespace rex::system::xam;
namespace apps {
using namespace rex::system;

XLiveBaseApp::XLiveBaseApp(KernelState* kernel_state) : App(kernel_state, 0xFC) {}

// http://mb.mirage.org/bugzilla/xliveless/main.c

X_HRESULT XLiveBaseApp::DispatchMessageSync(uint32_t message, uint32_t buffer_ptr,
                                            uint32_t buffer_length) {
  // NOTE: buffer_length may be zero or valid.
  auto buffer = memory_->TranslateVirtual(buffer_ptr);
  uint64_t count;
  {
    static std::mutex trace_mutex;
    static std::map<uint32_t, uint64_t> trace_counts;
    std::lock_guard<std::mutex> trace_lock(trace_mutex);
    count = ++trace_counts[message];
  }
  // Some requests retry every frame on failure. Keep the first calls and then report
  // cumulative counts at powers of two, without logging under the map lock.
  const bool sample = (count & (count - 1)) == 0;
  if (count <= 4 || sample) {
    live::NetLog("XLiveBaseApp message {:08X} (buf={:08X} len={}, calls={})", message,
                 buffer_ptr, buffer_length, count);
  }
  auto accessible = [&](uint32_t addr, uint32_t size, bool write) {
    if (!addr || (addr & 3) || addr > UINT32_MAX - (size - 1)) return false;
    auto heap = memory_->LookupHeap(addr);
    if (!heap) return false;
    const auto access = heap->QueryRangeAccess(addr, addr + size - 1);
    return access == memory::PageAccess::kReadWrite ||
           (!write && access == memory::PageAccess::kReadOnly);
  };
  switch (message) {
    case 0x00058004: {
      // Called on startup, seems to just return a bool in the buffer.
      assert_true(!buffer_length || buffer_length == 4);
      REXKRNL_DEBUG("XLiveBaseGetLogonId({:08X})", buffer_ptr);
      memory::store_and_swap<uint32_t>(buffer + 0, 1);  // ?
      return X_E_SUCCESS;
    }
    case 0x00058006: {
      assert_true(!buffer_length || buffer_length == 4);
      REXKRNL_DEBUG("XLiveBaseGetNatType({:08X})", buffer_ptr);
      memory::store_and_swap<uint32_t>(buffer + 0, 1);  // XONLINE_NAT_OPEN
      return X_E_SUCCESS;
    }
    case 0x00058007: {
      // Occurs if title calls XOnlineGetServiceInfo, expects dwServiceId
      // and pServiceInfo. pServiceInfo should contain pointer to
      // XONLINE_SERVICE_INFO structure.
      // buffer_ptr = service id, buffer_length = XONLINE_SERVICE_INFO*
      std::string server = REXCVAR_GET(net_title_server_ip);
      live::NetLog("XOnlineGetServiceInfo({:08X}) -> {}", buffer_ptr,
                   server.empty() ? "unavailable" : server);
      if (server.empty()) {
        return 0x80151802;  // ERROR_CONNECTION_INVALID
      }
      if (buffer_length) {
        auto info = memory_->TranslateVirtual<uint8_t*>(buffer_length);
        uint32_t ip = 0;
        inet_pton(AF_INET, server.c_str(), &ip);
        memory::store_and_swap<uint32_t>(info + 0, buffer_ptr);
        std::memcpy(info + 4, &ip, 4);
        memory::store_and_swap<uint16_t>(info + 8,
                                         static_cast<uint16_t>(REXCVAR_GET(net_title_server_port)));
        memory::store_and_swap<uint16_t>(info + 10, 0);
      }
      return X_E_SUCCESS;
    }
    case 0x00058009: {
      // XContentGetMarketplaceCounts: user, title, categories, result pointer.
      // No marketplace is connected. Report an empty offer list, leaving
      // installed content alone. XMsgStartIORequest completes the overlapped.
      if (buffer_length != 16 || !accessible(buffer_ptr, 16, false)) {
        return X_E_INVALIDARG;
      }
      const auto output = memory::load_and_swap<uint32_t>(buffer + 12);
      if (!accessible(output, 8, true)) {
        return X_E_INVALIDARG;
      }
      auto counts = memory_->TranslateVirtual<uint8_t*>(output);
      memory::store_and_swap<uint32_t>(counts, 0);      // NewDownloadCount
      memory::store_and_swap<uint32_t>(counts + 4, 0);  // TotalDownloadCount
      return X_E_SUCCESS;
    }
    case 0x00058020: {
      // sub_82FCCC60 / MP sub_826E3438 append five 16-byte descriptors.
      // arg2 is their address, not a byte count. Each contains a signed
      // pointer in its last eight bytes. The wrapper owns and frees arg1.
      if (!buffer_ptr || !accessible(buffer_length, 516, false)) {
        return X_E_INVALIDARG;
      }
      auto args = memory_->TranslateVirtual<uint8_t*>(buffer_length);
      auto load = [](const uint8_t* p) { return memory::load_and_swap<uint32_t>(p); };
      if (load(args + 512) != 5) return X_E_INVALIDARG;
      uint32_t ptr[5];
      for (unsigned i = 0; i < 5; ++i) {
        auto slot = args + i * 16;
        ptr[i] = load(slot + 12);
        if (load(slot) != 4 || !accessible(ptr[i], 4, i >= 3)) return X_E_INVALIDARG;
      }
      auto value = [&](unsigned i) { return load(memory_->TranslateVirtual<uint8_t*>(ptr[i])); };
      const auto user = value(0), start = value(1), count_requested = value(2);
      if (user >= 4 || start >= 100 || !count_requested || count_requested > 100 ||
          ptr[3] == ptr[4]) {
        return X_E_INVALIDARG;
      }
      // Both titles reserve 19600 bytes for 100 friends. XUID at +0,
      // gamertag at +8, state at +24 (82321708). Report offline friends.
      constexpr uint32_t stride = 196;
      auto e = make_object<XStaticUntypedEnumerator>(kernel_state_, count_requested, stride);
      auto status = e->Initialize(user, app_id(), message, 0, 0);
      if (XFAILED(status)) {
        e->ReleaseHandle();
        return status;
      }
      const auto contacts = live::LocalFriends(user);
      for (size_t i = start; i < contacts.size() && i < start + count_requested; ++i) {
        auto row = e->AppendItem();
        std::memset(row, 0, stride);
        memory::store_and_swap<uint64_t>(row, contacts[i].xuid);
        std::memcpy(row + 8, contacts[i].name.data(), contacts[i].name.size());
      }
      memory::store_and_swap<uint32_t>(memory_->TranslateVirtual<uint8_t*>(ptr[3]),
                                       stride * count_requested);
      memory::store_and_swap<uint32_t>(memory_->TranslateVirtual<uint8_t*>(ptr[4]), e->handle());
      return X_E_SUCCESS;
    }
    case 0x00058023: {
      // Campaign handles accepted co-op invites before XAM. There is
      // no pending system invite here. Do not write a fictitious session.
      return X_HRESULT_FROM_WIN32(X_ERROR_NOT_FOUND);
    }
    case 0x00058046: {
      // Required to be successful for 4D530910 to detect signed-in profile
      // Doesn't seem to set anything in the given buffer, probably only takes
      // input
      REXKRNL_DEBUG("XLiveBaseUnk58046({:08X}, {:08X}) unimplemented", buffer_ptr, buffer_length);
      return X_E_SUCCESS;
    }
    case 0x00058037: {
      REXKRNL_DEBUG("XPresenceInitialize({:08X}, {:08X})", buffer_ptr, buffer_length);
      return X_E_SUCCESS;
    }
    case 0x0005800E: {
      // MP sub_826E3920 reads status at +16 and passes BOOL* as arg2.
      if (!accessible(buffer_ptr, 20, true)) return X_E_INVALIDARG;
      const bool valid = accessible(buffer_length, 4, true) &&
                         memory::load_and_swap<uint32_t>(buffer) < 4;
      memory::store_and_swap<uint32_t>(buffer + 16, valid ? 0 : X_ERROR_INVALID_PARAMETER);
      if (!valid) return X_E_INVALIDARG;
      const auto muted = live::IsMuted(memory::load_and_swap<uint32_t>(buffer),
                                       memory::load_and_swap<uint64_t>(buffer + 8));
      memory::store_and_swap<uint32_t>(memory_->TranslateVirtual<uint8_t*>(buffer_length), muted);
      return X_E_SUCCESS;
    }
  }
  if (sample) {
    REXKRNL_ERROR(
        "Unimplemented XLIVEBASE message app={:08X}, msg={:08X}, arg1={:08X}, "
        "arg2={:08X}, calls={}",
        app_id(), message, buffer_ptr, buffer_length, count);
  }
  return X_E_FAIL;
}

}  // namespace apps
}  // namespace xam
}  // namespace kernel
}  // namespace rex
