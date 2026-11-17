// openportroid.h - The OpenPortroid server's network (openportroid.com): what the
// game (openportroid_net.cpp) and the server (ArmyOfTwoOpenPortroid, common/relay_server.cpp) share.
//
// Every player signed in to the server has an address in 127.128.0.0/10 (a
// virtual LAN on each PC's loopback, as the first game's Steam play has in
// 127.64.0.0/10). The game's UDP to such an address (the game on 1000, the
// presence service on ao2_invite_port) goes to that player straight through
// both routers when NAT punching works, else through the server.
//
// Datagrams (UDP, the server's ao2_openportroid_port), a 4-byte head
// "OPN" + type, then (addresses and ports in network order):
//   H  player -> server  key[16], count, count x (ip, port): sign in, every 15 s
//   W  server -> player  virtual ip, public ip, public port: signed in
//   C  player -> server  virtual ip: introduce us
//   P  server -> player  virtual ip, public ip, port, count, count x (ip, port):
//                        a player to punch through to (its public and LAN ends)
//   R  player -> server  to virtual ip, payload: relay this
//   r  server -> player  from virtual ip, payload: relayed
//   K  player -> player  from virtual ip, to virtual ip: punch (answered by k)
//   k  player -> player  from virtual ip, to virtual ip: punch answer
//   D  player -> player  from virtual ip, payload: straight
//   I  anyone -> server  status check (the launcher), answered by i
// A payload is the source port, the destination port, then the datagram.
#pragma once

#include <cstdint>

namespace ao2::opnet
{
  constexpr char kMagic[3] = {'O', 'P', 'N'};
  constexpr uint16_t kDefaultPort = 18500;
  constexpr int kKeySize = 16;

  // 127.128.0.0/10 (network order, as in sockaddr_in).
  inline bool IsVirtual(uint32_t ip)
  {
    return (ip & 0xFF) == 127 && ((ip >> 8) & 0xC0) == 0x80;
  }
} // namespace ao2::opnet
